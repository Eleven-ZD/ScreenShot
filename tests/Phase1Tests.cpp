#include "app/Settings.h"
#include "app/CaptureSession.h"
#include "io/ImageExport.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>

#include <objbase.h>
#include <winrt/base.h>

#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace {

using namespace screenshot;

void Check(bool condition, const char* text) {
    if (!condition) {
        throw std::runtime_error(text);
    }
}

class TestDirectory {
public:
    TestDirectory() {
        GUID id{};
        winrt::check_hresult(CoCreateGuid(&id));
        wchar_t name[40]{};
        StringFromGUID2(id, name, static_cast<int>(std::size(name)));
        path = std::filesystem::temp_directory_path() / (std::wstring(L"ScreenshotTool-Test-") + name);
        std::filesystem::create_directory(path);
    }
    ~TestDirectory() {
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(path, error)) {
            std::filesystem::remove(entry.path(), error);
        }
        std::filesystem::remove(path, error);
    }
    std::filesystem::path path;
};

void SettingsDefaults() {
    TestDirectory temporary;
    const auto path = temporary.path / L"settings.json";
    Check(LoadSettings(path).captureHotkey == Hotkey{}, "missing settings should use defaults");
    std::ofstream(path) << "broken";
    Check(LoadSettings(path).captureHotkey == Hotkey{}, "broken JSON should use defaults");
    std::ofstream(path) << "{\"version\":9}";
    Check(LoadSettings(path).captureHotkey == Hotkey{}, "unknown versions should use defaults");
}

void SettingsRoundTrip() {
    TestDirectory temporary;
    const auto path = temporary.path / L"settings.json";
    Settings settings{{MOD_ALT | MOD_SHIFT, 'F'}, temporary.path / L"截图目录"};
    settings.selectionMode = SelectionMode::MultiWindow;
    settings.quickSaveFormat = QuickSaveFormat::Jpeg;
    settings.recordingAudio = RecordingAudio::Both;
    settings.recordingFps = 48;
    settings.captureDelay = CaptureDelay::Seconds5;
    settings.afterCapture = AfterCaptureMode::ChooseAction;
    settings.snapToWindows = false;
    settings.showMagnifier = false;
    settings.keepEditingAfterOutput = false;
    settings.showHints = false;
    settings.selectionBorder = SelectionBorder::Thick;
    Check(SUCCEEDED(SaveSettings(path, settings)), "settings save failed");
    Check(LoadSettings(path) == settings, "all settings and Unicode folder should round trip");
}

/// Check that legacy values survive and malformed new fields fall back individually.
void SettingsUpgrade() {
    TestDirectory temporary;
    const auto path = temporary.path / L"settings.json";
    std::ofstream(path) << R"({"version":1,"captureHotkey":{"modifiers":3,"virtualKey":70},"saveDirectory":"C:/Shots"})";
    auto result = LoadSettings(path);
    Check(result.captureHotkey == Hotkey{3, 'F'} && result.saveDirectory == L"C:/Shots", "legacy settings were lost");
    Check(result.keepEditingAfterOutput && result.showMagnifier && result.selectionBorder == SelectionBorder::Standard,
          "legacy file should get new defaults");
    std::ofstream(path) << R"({"version":2,"captureHotkey":{"modifiers":"invalid","virtualKey":70},"quickSaveFormat":88,"showMagnifier":false})";
    result = LoadSettings(path);
    Check(result.captureHotkey == Hotkey{} && result.quickSaveFormat == QuickSaveFormat::Png && !result.showMagnifier,
          "invalid fields should not reset valid choices");
}

/// An undone revision must retain its identity even when its redo branch is replaced.
void StableAnnotationRevision() {
    auto source = std::make_shared<const CpuImage>(CpuImage::Allocate(10, 10));
    Annotation prior;
    prior.id = 10;
    prior.points = {{1, 1}, {3, 3}};
    AnnotationDocument document(source, {0, 0, 10, 10}, {}, {std::make_shared<const Annotation>(prior)});
    const auto baseline = document.Revision();
    Check(!document.CanUndo() && document.Freeze().annotations.front()->id == 10, "load as clean baseline");
    Check(document.Add(prior) == 11, "new ID must follow loaded marks");
    const auto oldBranch = document.Revision();
    Check(document.Undo() && document.Revision() == baseline, "undo restores identity");
    Check(document.SetCrop({1, 1, 9, 9}) && document.Revision() != oldBranch && !document.CanRedo(),
          "replacing the redo branch must produce a different identity");
}

void CrossMonitorCrop() {
    const std::array screens{RectPx{-1920, 0, 0, 1080}, RectPx{0, 200, 2560, 1640}};
    const auto tiles = PlanTiles({-100, 100, 100, 300}, screens);
    Check(tiles.size() == 2, "crop should span two screens");
    Check(tiles[0].destination == RectPx{0, 0, 100, 200}, "incorrect left tile position");
    Check(tiles[1].destination == RectPx{100, 100, 200, 200}, "incorrect right tile position");
    Check(tiles[1].source == RectPx{0, 0, 100, 100}, "incorrect right tile local crop");
    Check(MakeSelection({20, 9}, {-2, 3}) == RectPx{-2, 3, 20, 9}, "reverse drag");
    Check(PlanTiles({0, 0, 10, 200}, screens).empty(), "touching edges have no pixels");
    Check(PlanTiles({0, 0, 0, 0}, screens).empty(), "an empty selection has no tiles");
    Check(ScaleBounds({0, 0, 9, 9}, 0.5f) == RectPx{0, 0, 5, 5}, "pin edit viewport rounds outward");
    Check(ScreenToImage({-96, 14}, {-100, 10}, 0.5f) == PointPx{8, 8}, "pin edit mouse mapping");
}

void StaleCaptureResult() {
    Check(!CaptureSession::AcceptsResult(false, 1, 1), "cancelled session must discard result");
    Check(!CaptureSession::AcceptsResult(true, 2, 1), "new session must discard old result");
    Check(CaptureSession::AcceptsResult(true, 2, 2), "current session must accept result");
}

void AnnotationHistory() {
    const ImageSource image = std::make_shared<const CpuImage>(CpuImage::Allocate(8, 8));
    AnnotationDocument document(image, {0, 0, 8, 8});
    Annotation arrow;
    arrow.tool = AnnotationTool::Arrow;
    arrow.points = {{0, 0}, {5, 5}};
    const auto arrowId = document.Add(arrow);
    Annotation text;
    text.tool = AnnotationTool::Text;
    text.text = L"文字";
    text.points = {{1, 1}};
    const auto textId = document.Add(text);
    const auto frozen = document.Freeze();
    Check(document.SetCrop({0, 0, 6, 6}), "crop change");
    Check(document.Undo() && document.Freeze().crop == RectPx{0, 0, 8, 8}, "undo crop only");
    Check(document.Undo() && document.Freeze().annotations.size() == 1, "undo last annotation");
    Check(document.Redo() && document.Freeze().annotations[1]->id == textId, "redo preserves annotation identity");
    Check(document.Remove(arrowId) && !document.Redo(), "new edit replaces redo history");
    Check(frozen.annotations.size() == 2 && frozen.crop.Width() == 8, "frozen revision is immutable");
}

void PngAlphaRoundTrip() {
    auto image = CpuImage::Allocate(2, 1);
    const Bgra8 pixel{23, 95, 188, 255};
    std::memcpy(image.bytes.data() + 4, &pixel, sizeof(pixel));
    const auto png = EncodePng(image);
    Check(std::holds_alternative<std::vector<std::byte>>(png), "PNG encoding");
    const auto decoded = DecodeImage(std::get<std::vector<std::byte>>(png));
    Check(std::holds_alternative<CpuImage>(decoded), "PNG decoding");
    const auto& result = std::get<CpuImage>(decoded);
    Check(result.Pixel({0, 0}).alpha == 0 && result.Pixel({1, 0}) == pixel, "PNG alpha or colors lost");
}

void JpegFlattensAlpha() {
    TestDirectory temporary;
    const auto path = temporary.path / L"alpha.jpg";
    auto image = CpuImage::Allocate(16, 16);
    Check(SUCCEEDED(SaveImage(image, ImageFormat::Jpeg, path, false)), "JPEG encoding");
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    Check(size > 0, "JPEG file");
    std::vector<std::byte> bytes(static_cast<size_t>(size));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    const auto decoded = DecodeImage(bytes);
    Check(std::holds_alternative<CpuImage>(decoded), "JPEG decoding");
    const auto pixel = std::get<CpuImage>(decoded).Pixel({8, 8});
    Check(pixel.red >= 250 && pixel.green >= 250 && pixel.blue >= 250, "JPEG alpha should flatten to white");
}

void ExportKeepsOriginalOnFailure() {
    TestDirectory temporary;
    const auto path = temporary.path / L"existing.png";
    std::ofstream(path, std::ios::binary) << "original";
    const auto image = CpuImage::Allocate(1, 1);
    Check(FAILED(SaveImage(image, ImageFormat::Png, path, false)), "no-overwrite collision");
    const HANDLE owner = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    Check(owner != INVALID_HANDLE_VALUE, "test lock failed");
    const HRESULT replaced = SaveImage(image, ImageFormat::Png, path, true);
    CloseHandle(owner);
    Check(FAILED(replaced), "file in use must not be replaced");
    std::ifstream source(path, std::ios::binary);
    const std::string contents{std::istreambuf_iterator<char>(source), {}};
    Check(contents == "original", "existing file was modified");
}

void PinCropOwnsOnlySelectedPixels() {
    const auto original = std::make_shared<const CpuImage>(CpuImage::Allocate(4, 4));
    auto shape = std::make_shared<Annotation>();
    shape->points = {{2, 2}};
    const DocumentView view{original, {1, 1, 3, 3}, {shape}};
    const auto selected = std::make_shared<const CpuImage>(CpuImage::Allocate(2, 2));
    const auto asset = RebasePinAsset(selected, view);
    Check(asset.base->width == 2 && asset.base->height == 2, "pin retains only selected pixels");
    Check(asset.annotations[0]->points[0] == PointPx{1, 1}, "pin annotation coordinates");
    Check(original.use_count() == 2, "pin retains the desktop source");
}

void CaptureP95Test() {
    std::vector<double> samples;
    for (int sample = 20; sample > 0; --sample) {
        samples.push_back(sample);
    }
    Check(CaptureP95(std::move(samples)) == 19, "nearest-rank P95 should be 19");
}

}

int main(int argc, char* argv[]) {
    try {
        winrt::init_apartment();
        const std::string_view name = argc == 2 ? argv[1] : "";
        struct Test { std::string_view name; void (*run)(); };
        const Test tests[] = {
            {"SettingsDefaults", SettingsDefaults}, {"SettingsRoundTrip", SettingsRoundTrip}, {"SettingsUpgrade", SettingsUpgrade},
            {"StableAnnotationRevision", StableAnnotationRevision},
            {"CrossMonitorCrop", CrossMonitorCrop}, {"StaleCaptureResult", StaleCaptureResult},
            {"AnnotationHistory", AnnotationHistory}, {"PngAlphaRoundTrip", PngAlphaRoundTrip},
            {"JpegFlattensAlpha", JpegFlattensAlpha}, {"ExportKeepsOriginalOnFailure", ExportKeepsOriginalOnFailure},
            {"PinCropOwnsOnlySelectedPixels", PinCropOwnsOnlySelectedPixels}, {"CaptureP95", CaptureP95Test}
        };
        const auto test = std::ranges::find(tests, name, &Test::name);
        if (test == std::end(tests)) {
            throw std::runtime_error("unknown test");
        }
        test->run();
        winrt::uninit_apartment();
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "%s\n", winrt::to_string(error.message()).c_str());
    }
    return 1;
}
