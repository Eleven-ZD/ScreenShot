#include "scroll/ScrollTileStore.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace screenshot {

HRESULT ScrollTileStore::Append(const CpuImage& image, int sourceStart, int replaceTail) {
    if (!image.Valid() || replaceTail < 0) return E_INVALIDARG;
    const bool vertical = direction_ == ScrollDirection::Vertical;
    const int oldExtent = vertical ? bounds_.Height() : bounds_.Width();
    const int extent = vertical ? image.height : image.width;
    if (sourceStart < 0 || sourceStart >= extent || replaceTail > oldExtent ||
        (!bounds_.Empty() && (vertical ? image.width != bounds_.Width() : image.height != bounds_.Height()))) return E_INVALIDARG;
    const int origin = (vertical ? bounds_.bottom : bounds_.right) - replaceTail;
    const auto end = static_cast<int64_t>(origin) + extent - sourceStart;
    const auto begin = vertical ? bounds_.top : bounds_.left;
    if (end > INT_MAX || end - begin > INT_MAX) return E_INVALIDARG;
    const RectPx chunk = vertical ? RectPx{0, sourceStart, image.width, image.height}
                                  : RectPx{sourceStart, 0, image.width, image.height};
    const auto output = vertical ? RectPx{0, origin, chunk.Width(), static_cast<int>(end)}
                                 : RectPx{origin, 0, static_cast<int>(end), chunk.Height()};
    auto retained = bounds_;
    if (vertical) retained.bottom = origin;
    else retained.right = origin;
    return WriteStrip(image, chunk, output, retained);
}

HRESULT ScrollTileStore::Prepend(const CpuImage& image, int sourceEnd, int replaceHead) {
    if (!image.Valid() || bounds_.Empty() || replaceHead < 0 || sourceEnd <= 0) return E_INVALIDARG;
    const bool vertical = direction_ == ScrollDirection::Vertical;
    const int oldExtent = vertical ? bounds_.Height() : bounds_.Width();
    if (replaceHead > oldExtent || sourceEnd > (vertical ? image.height : image.width) ||
        (vertical ? image.width != bounds_.Width() : image.height != bounds_.Height())) return E_INVALIDARG;
    const int end = (vertical ? bounds_.top : bounds_.left) + replaceHead;
    const auto begin = static_cast<int64_t>(end) - sourceEnd;
    if (begin < INT_MIN || (vertical ? bounds_.bottom : bounds_.right) - begin > INT_MAX) return E_INVALIDARG;
    const RectPx chunk = vertical ? RectPx{0, 0, image.width, sourceEnd} : RectPx{0, 0, sourceEnd, image.height};
    const auto output = vertical ? RectPx{0, static_cast<int>(begin), chunk.Width(), end}
                                 : RectPx{static_cast<int>(begin), 0, end, chunk.Height()};
    auto retained = bounds_;
    if (vertical) retained.top = end;
    else retained.left = end;
    return WriteStrip(image, chunk, output, retained);
}

HRESULT ScrollTileStore::WriteStrip(const CpuImage& image, RectPx chunk, RectPx output, RectPx retained) {
    const size_t row = static_cast<size_t>(chunk.Width()) * 4;
    const auto writeSize = static_cast<uint64_t>(row) * chunk.Height();
    if (writeSize > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max()) - bytes_) return E_INVALIDARG;
    if (!file_) {
        const auto directory = cacheDirectory_.empty() ? std::filesystem::temp_directory_path() : cacheDirectory_;
        auto file = AtomicFile::Create(directory / L"ScreenshotTool-scroll");
        if (const auto* failure = std::get_if<Failure>(&file)) return failure->code;
        file_.emplace(std::get<AtomicFile>(std::move(file)));
    }
    std::vector<Tile> next;
    next.reserve(tiles_.size() + 1);
    for (const auto& tile : tiles_) {
        const auto keep = Intersect(tile.output, retained);
        if (keep.Empty()) continue;
        next.push_back({keep, tile.offset + static_cast<uint64_t>(keep.top - tile.output.top) * tile.stride +
                              static_cast<uint64_t>(keep.left - tile.output.left) * 4, tile.stride});
    }
    next.push_back({output, bytes_, row});
    std::fstream writer(file_->TempPath(), std::ios::binary | std::ios::in | std::ios::out);
    writer.seekp(static_cast<std::streamoff>(bytes_));
    for (int y = chunk.top; y < chunk.bottom && writer; ++y) {
        const auto* src = image.bytes.data() + y * image.stride + chunk.left * 4;
        writer.write(reinterpret_cast<const char*>(src), static_cast<std::streamsize>(row));
    }
    writer.close();
    if (!writer) return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
    tiles_ = std::move(next);
    bytes_ += writeSize;
    bounds_ = Unite(retained, output);
    return S_OK;
}

HRESULT ScrollTileStore::ReadRows(RectPx crop, uint32_t first, uint32_t count, std::span<std::byte> out) const {
    if (!file_ || crop.Empty() || Intersect(crop, bounds_) != crop ||
        static_cast<uint64_t>(first) + count > static_cast<uint32_t>(crop.Height())) return E_INVALIDARG;
    const auto stride = static_cast<size_t>(crop.Width()) * 4;
    if (!stride || count > out.size() / stride) return E_INVALIDARG;
    std::ifstream reader(file_->TempPath(), std::ios::binary);
    if (!reader) return E_FAIL;
    const RectPx rows{crop.left, crop.top + static_cast<int>(first), crop.right,
                      crop.top + static_cast<int>(first + count)};
    for (const auto& tile : tiles_) {
        const auto part = Intersect(rows, tile.output);
        if (part.Empty()) continue;
        const auto countBytes = static_cast<std::streamsize>(part.Width()) * 4;
        for (int y = part.top; y < part.bottom; ++y) {
            const uint64_t start = tile.offset + static_cast<uint64_t>(y - tile.output.top) * tile.stride +
                                   static_cast<uint64_t>(part.left - tile.output.left) * 4;
            reader.seekg(static_cast<std::streamoff>(start));
            auto* destination = out.data() + (y - rows.top) * stride + (part.left - rows.left) * 4;
            if (!reader.read(reinterpret_cast<char*>(destination), countBytes)) return E_FAIL;
        }
    }
    return S_OK;
}

}
