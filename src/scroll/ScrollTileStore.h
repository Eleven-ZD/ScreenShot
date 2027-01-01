#pragma once

#include "io/AtomicFile.h"
#include "scroll/ScrollStitcher.h"

#include <fstream>

namespace screenshot {

/// Stores confirmed strips in a temporary file. Failed writes leave the confirmed image intact.
class ScrollTileStore {
public:
    explicit ScrollTileStore(ScrollDirection direction, std::filesystem::path cacheDirectory = {})
        : direction_(direction), cacheDirectory_(std::move(cacheDirectory)) {}
    HRESULT Append(const CpuImage& image, int sourceStart, int replaceTail);
    HRESULT Prepend(const CpuImage& image, int sourceEnd, int replaceHead);
    HRESULT ReadRows(RectPx crop, uint32_t first, uint32_t count, std::span<std::byte> out) const;
    RectPx Bounds() const noexcept { return bounds_; }

private:
    struct Tile { RectPx output; uint64_t offset; size_t stride; };
    HRESULT WriteStrip(const CpuImage& image, RectPx source, RectPx output, RectPx retained);
    ScrollDirection direction_;
    std::filesystem::path cacheDirectory_;
    std::optional<AtomicFile> file_;
    std::vector<Tile> tiles_;
    RectPx bounds_;
    uint64_t bytes_{};
};

}
