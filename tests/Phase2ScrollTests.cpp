#include "Phase2TestKit.h"
#include "io/ImageExport.h"
#include "scroll/ScrollCaptureSession.h"

#include <fstream>

using namespace screenshot;

namespace phase2 {
namespace {

CpuImage Page(ScrollDirection direction, int offset, int header = 0, int footer = 0, bool repeated = false,
              int viewportExtent = 40) {
    const bool vertical = direction == ScrollDirection::Vertical;
    auto image = CpuImage::Allocate(vertical ? 24 : viewportExtent, vertical ? viewportExtent : 24);
    for (int y = 0; y < image.height; ++y) {
        for (int x = 0; x < image.width; ++x) {
            const int along = vertical ? y : x;
            const int across = vertical ? x : y;
            const unsigned line = along + offset;
            const auto value = static_cast<uint8_t>(along < header ? 4 :
                along >= viewportExtent - footer ? 248 :
                repeated ? 45 + (line % 4) * 50 :
                ((line * 1234567u + static_cast<unsigned>(across) * 521u) ^
                 (line * 26709u * (across + 9))) % 201 + 24);
            Put(image, x, y, {value, value, value, 255});
        }
    }
    return image;
}

void ScrollVerticalOverlap() {
    ScrollCaptureSession capture(ScrollDirection::Vertical);
    Check(capture.Push(Page(ScrollDirection::Vertical, 0)).bounds.Height() == 40, "initial vertical viewport");
    const auto next = capture.Push(Page(ScrollDirection::Vertical, 8));
    Check(SUCCEEDED(next.status) && next.kind == StitchKind::Appended && next.bounds.Height() == 48,
          "vertical overlap should add eight rows");
}

void ScrollHorizontalOverlap() {
    ScrollCaptureSession capture(ScrollDirection::Horizontal);
    capture.Push(Page(ScrollDirection::Horizontal, 0));
    const auto next = capture.Push(Page(ScrollDirection::Horizontal, 8));
    Check(SUCCEEDED(next.status) && next.kind == StitchKind::Appended && next.bounds.Width() == 48,
          "horizontal overlap should add eight columns");
}

void ScrollBidirectional() {
    for (const auto direction : {ScrollDirection::Vertical, ScrollDirection::Horizontal}) {
        ScrollCaptureSession capture(direction);
        const bool vertical = direction == ScrollDirection::Vertical;
        for (const int offset : {8, 16, 8, 0, 8, 16, 24}) {
            const auto update = capture.Push(Page(direction, offset, 4, 3));
            Check(SUCCEEDED(update.status) && (update.kind == StitchKind::Appended || update.kind == StitchKind::Revisited),
                  "match after reversing the scroll direction");
            Check((vertical ? update.viewport.top : update.viewport.left) == offset - 8, "viewport tracks the signed scroll position");
        }
        const auto store = capture.Finish();
        const auto bounds = store->Bounds();
        Check(bounds == (vertical ? RectPx{0, -8, 24, 56} : RectPx{-8, 0, 56, 24}), "grow both ends without duplicating a revisited strip");
        auto pixels = CpuImage::Allocate(bounds.Width(), bounds.Height());
        Check(SUCCEEDED(store->ReadRows(bounds, 0, pixels.height, pixels.bytes)) &&
              pixels.bytes == Page(direction, 0, 4, 3, false, 64).bytes, "stitch both directions with a single header and footer");
    }
}

void ScrollRepeatedPattern() {
    ScrollStitcher stitcher(ScrollDirection::Vertical);
    stitcher.Push(Page(ScrollDirection::Vertical, 0, 0, 0, true));
    const auto result = stitcher.Push(Page(ScrollDirection::Vertical, 2, 0, 0, true));
    Check(result.kind == StitchKind::Ambiguous, "ambiguous periodic data should not append");
}

void ScrollFixedHeader() {
    constexpr auto direction = ScrollDirection::Vertical;
    ScrollCaptureSession capture(direction);
    capture.Push(Page(direction, 0, 4, 3));
    const auto next = capture.Push(Page(direction, 8, 4, 3));
    Check(SUCCEEDED(next.status) && next.kind == StitchKind::Appended && next.bounds.Height() == 48,
          "fixed header and footer should appear once");
    const auto image = capture.Finish();
    auto output = CpuImage::Allocate(24, 48);
    Check(SUCCEEDED(image->ReadRows(image->Bounds(), 0, 48, output.bytes)), "read stitched page");
    Check(output.Pixel({0, 2}).red == 4 && output.Pixel({0, 46}).red == 248 &&
          output.Pixel({0, 38}).red != 248, "footer position");
}

void ScrollPartialFailure() {
    TemporaryDirectory temporary;
    ScrollTileStore store(ScrollDirection::Vertical, temporary.path);
    const auto page = Page(ScrollDirection::Vertical, 0);
    Check(SUCCEEDED(store.Append(page, 0, 0)), "first strip");
    const auto cache = std::filesystem::directory_iterator(temporary.path)->path();
    winrt::handle readOnly(CreateFileW(cache.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, nullptr));
    Check(readOnly && readOnly.get() != INVALID_HANDLE_VALUE, "lock strip cache for writes");
    Check(FAILED(store.Append(Page(ScrollDirection::Vertical, 8), 32, 0)), "expected cache write failure");
    Check(FAILED(store.Prepend(page, 8, 0)), "expected cache write failure when prepending");
    readOnly.close();
    auto pixels = CpuImage::Allocate(page.width, page.height);
    Check(store.Bounds() == RectPx{0, 0, 24, 40}, "failed append advanced dimensions");
    Check(SUCCEEDED(store.ReadRows(store.Bounds(), 0, 40, pixels.bytes)) && pixels.bytes == page.bytes,
          "failed append removed confirmed rows");
}

void LongPngRowExport() {
    TemporaryDirectory temporary;
    ScrollTileStore store(ScrollDirection::Horizontal, temporary.path);
    const auto first = Solid(24, 36, {12, 34, 56, 255});
    const auto second = Solid(20, 36, {80, 100, 120, 255});
    Check(SUCCEEDED(store.Append(first, 0, 0)) && SUCCEEDED(store.Append(second, 0, 0)), "store two horizontal tiles");
    const auto crop = ScrollCaptureSession::Trim(store.Bounds(), ScrollDirection::Horizontal, 3, 2);
    const auto path = temporary.path / L"long.png";
    Check(SUCCEEDED(SavePngRows(crop.Width(), crop.Height(), [&](uint32_t firstRow, uint32_t count, std::span<std::byte> out) {
        return store.ReadRows(crop, firstRow, count, out);
    }, path, false)), "streamed PNG");
    std::ifstream data(path, std::ios::binary | std::ios::ate);
    const auto size = data.tellg();
    Check(size > 0, "read streamed PNG");
    std::vector<std::byte> bytes(static_cast<size_t>(size));
    data.seekg(0);
    Check(static_cast<bool>(data.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))),
          "complete PNG file");
    const auto image = DecodeImage(bytes);
    const auto& pixels = std::get<CpuImage>(image);
    Check(pixels.width == 39 && pixels.height == 36, "trimmed size");
    Check(pixels.Pixel({20, 35}) == first.Pixel({0, 0}) && pixels.Pixel({21, 35}) == second.Pixel({0, 0}),
          "stripe boundary in last row");
}

}

void AddScrollTests(std::vector<Test>& out) {
    out.insert(out.end(), {{"ScrollVerticalOverlap", ScrollVerticalOverlap}, {"ScrollHorizontalOverlap", ScrollHorizontalOverlap},
        {"ScrollBidirectional", ScrollBidirectional},
        {"ScrollRepeatedPattern", ScrollRepeatedPattern}, {"ScrollFixedHeader", ScrollFixedHeader},
        {"ScrollPartialFailure", ScrollPartialFailure}, {"LongPngRowExport", LongPngRowExport}});
}
}
