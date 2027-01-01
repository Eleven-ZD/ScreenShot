#include "recognition/RecognitionService.h"

#include <tesseract/baseapi.h>
#include <tesseract/ocrclass.h>
#include <tesseract/resultiterator.h>
#include <ZXing/ReadBarcode.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace screenshot {

namespace {

std::filesystem::path ModelDirectory() {
    std::wstring name(32768, L'\0');
    const auto count = GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size()));
    if (!count || count == name.size()) return {};
    name.resize(count);
    return std::filesystem::path(name).parent_path() / L"tessdata";
}

struct Raster {
    int width{};
    int height{};
    int scale{1};
    std::vector<uint8_t> grayscale;
};

Raster Grayscale(const CpuImage& image) {
    Raster result;
    while (static_cast<int64_t>(image.width / result.scale) * (image.height / result.scale) > 12 * 1024 * 1024) {
        ++result.scale;
    }
    result.width = (image.width + result.scale - 1) / result.scale;
    result.height = (image.height + result.scale - 1) / result.scale;
    result.grayscale.resize(static_cast<size_t>(result.width) * result.height);
    for (int y = 0; y < result.height; ++y) for (int x = 0; x < result.width; ++x) {
        const auto p = image.Pixel({x * result.scale, y * result.scale});
        const unsigned luma = (77u * p.red + 150u * p.green + 29u * p.blue) >> 8;
        result.grayscale[static_cast<size_t>(y) * result.width + x] =
            static_cast<uint8_t>((luma * p.alpha + 255u * (255 - p.alpha)) / 255);
    }
    return result;
}

bool CancelOcr(void* cancel, int) {
    return static_cast<const std::stop_token*>(cancel)->stop_requested();
}

// Tesseract supplies UTF-8 paths; open the model through the native wide filesystem API.
bool ReadModelFile(const char* filename, std::vector<char>* data) {
    try {
        const auto name = std::filesystem::path(winrt::to_hstring(filename).c_str());
        std::ifstream stream(name, std::ios::binary | std::ios::ate);
        const auto size = stream.tellg();
        if (size <= 0 || size > 128 * 1024 * 1024) return false;
        data->resize(static_cast<size_t>(size));
        stream.seekg(0);
        return static_cast<bool>(stream.read(data->data(), static_cast<std::streamsize>(data->size())));
    } catch (...) {
        return false;
    }
}

Result<RecognitionResult> ReadText(const RecognitionRequest& request, const Raster& raster,
                                   std::stop_token stop, RecognitionResult result, const std::filesystem::path& directory) {
    const auto model = directory.empty() ? ModelDirectory() : directory;
    if (model.empty() || !std::filesystem::is_regular_file(model / L"eng.traineddata") ||
        !std::filesystem::is_regular_file(model / L"chi_sim.traineddata")) {
        return Failure{HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), L"找不到本地中英文 OCR 模型。"};
    }
    tesseract::TessBaseAPI engine;
    const auto path = winrt::to_string(winrt::hstring(model.c_str()));
    if (engine.Init(path.c_str(), 0, "chi_sim+eng", tesseract::OEM_LSTM_ONLY,
                    nullptr, 0, nullptr, nullptr, false, ReadModelFile) != 0) {
        return Failure{E_FAIL, L"无法加载本地 OCR 模型。"};
    }
    engine.SetPageSegMode(tesseract::PSM_AUTO);
    engine.SetImage(raster.grayscale.data(), raster.width, raster.height, 1, raster.width);
    engine.SetSourceResolution(144);
    if (raster.width / raster.height >= 3 && !stop.stop_requested()) {
        // Automatic layout can split one mixed-language line into separate blocks.
        engine.SetPageSegMode(tesseract::PSM_SINGLE_BLOCK);
        std::unique_ptr<tesseract::PageIterator> layout(engine.AnalyseLayout());
        const bool singleLine = layout && !layout->Empty(tesseract::RIL_TEXTLINE) &&
                                !layout->Next(tesseract::RIL_TEXTLINE);
        layout.reset();
        if (!singleLine) {
            engine.SetPageSegMode(tesseract::PSM_AUTO);
            engine.SetRectangle(0, 0, raster.width, raster.height);
        }
    }
    if (stop.stop_requested()) return Failure{E_ABORT, L"识别已取消。"};
    tesseract::ETEXT_DESC monitor;
    monitor.cancel = CancelOcr;
    monitor.cancel_this = &stop;
    if (engine.Recognize(&monitor) != 0) return Failure{E_ABORT, L"OCR 未完成。"};
    const std::unique_ptr<char[]> text(engine.GetUTF8Text());
    if (text) result.text = winrt::to_hstring(text.get()).c_str();
    const std::unique_ptr<tesseract::ResultIterator> words(engine.GetIterator());
    if (!words) return result;
    unsigned line = 0;
    do {
        if (words->IsAtBeginningOf(tesseract::RIL_TEXTLINE)) ++line;
        const std::unique_ptr<char[]> word(words->GetUTF8Text(tesseract::RIL_WORD));
        int l{}, t{}, r{}, b{};
        if (word && words->BoundingBox(tesseract::RIL_WORD, &l, &t, &r, &b)) {
            const auto bounds = Intersect({l * raster.scale, t * raster.scale, r * raster.scale, b * raster.scale},
                                          {0, 0, request.pixels.width, request.pixels.height});
            result.locations.push_back({winrt::to_hstring(word.get()).c_str(), bounds,
                                        words->Confidence(tesseract::RIL_WORD), line,
                                        std::clamp(words->BlanksBeforeWord(), 0, 16)});
        }
    } while (!stop.stop_requested() && words->Next(tesseract::RIL_WORD));
    if (stop.stop_requested()) return Failure{E_ABORT, L"识别已取消。"};
    return result;
}

}

Result<RecognitionResult> Recognize(const RecognitionRequest& request, std::stop_token stop,
                                    const std::filesystem::path& modelOverride) {
    if (!request.pixels.Valid()) return Failure{E_INVALIDARG, L"没有可识别的选区。"};
    if (stop.stop_requested()) return Failure{E_ABORT, L"识别已取消。"};
    RecognitionResult result{request.session, request.id, request.kind, {}, {}};
    const auto raster = Grayscale(request.pixels);
    if (request.kind == RecognitionKind::Text) return ReadText(request, raster, stop, std::move(result), modelOverride);
    auto options = ZXing::ReaderOptions().setFormats(ZXing::BarcodeFormat::QRCode).setTryHarder(true);
    const auto view = ZXing::ImageView(raster.grayscale.data(), raster.width, raster.height, ZXing::ImageFormat::Lum);
    for (const auto& barcode : ZXing::ReadBarcodes(view, options)) {
        if (stop.stop_requested()) return Failure{E_ABORT, L"识别已取消。"};
        if (!barcode.isValid()) continue;
        const std::wstring text(winrt::to_hstring(barcode.text()).c_str());
        if (!result.text.empty()) result.text += L"\r\n\r\n";
        result.text += text;
        RectPx bounds;
        for (const auto point : barcode.position()) {
            bounds = Unite(bounds, {point.x * raster.scale, point.y * raster.scale,
                                    point.x * raster.scale + 1, point.y * raster.scale + 1});
        }
        result.locations.push_back({text, bounds, 100});
    }
    return result;
}

RecognitionService::~RecognitionService() {
    {
        const std::scoped_lock lock(lock_);
        stopping_ = true;
        active_.request_stop();
        next_.reset();
    }
    ready_.notify_one();
    if (worker_.joinable()) worker_.join();
}

void RecognitionService::Start(RecognitionRequest request, RecognitionCompletion completion) {
    const std::scoped_lock lock(lock_);
    active_.request_stop();
    if (!worker_.joinable()) worker_ = std::thread([this] { Run(); });
    next_ = Job{std::move(request), std::move(completion)};
    ready_.notify_one();
}

void RecognitionService::Cancel(uint64_t session) noexcept {
    const std::scoped_lock lock(lock_);
    if (session_ == session) active_.request_stop();
    if (next_ && next_->request.session == session) next_.reset();
}

void RecognitionService::Run() {
    for (;;) {
        std::optional<Job> job;
        std::stop_token stop;
        {
            std::unique_lock lock(lock_);
            ready_.wait(lock, [this] { return stopping_ || next_; });
            if (stopping_) return;
            job.swap(next_);
            session_ = job->request.session;
            active_ = std::stop_source{};
            stop = active_.get_token();
        }
        Result<RecognitionResult> result = Failure{E_FAIL, L"无法处理这张图片。"};
        try { result = Recognize(job->request, stop); } catch (...) {}
        if (!stop.stop_requested()) job->completion(std::move(result));
    }
}

}
