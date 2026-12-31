#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace screenshot {

struct PointPx {
    int x{};
    int y{};
    bool operator==(const PointPx&) const = default;
};

/// Physical-pixel rectangle with inclusive left/top and exclusive right/bottom edges.
struct RectPx {
    int left{};
    int top{};
    int right{};
    int bottom{};

    int Width() const noexcept { return right - left; }
    int Height() const noexcept { return bottom - top; }
    bool Empty() const noexcept { return right <= left || bottom <= top; }
    bool Contains(PointPx point) const noexcept;
    bool operator==(const RectPx&) const = default;
};

struct TilePlacement {
    size_t sourceIndex;
    RectPx source;
    RectPx destination;
};

/// Normalize drag endpoints into a rectangle.
RectPx MakeSelection(PointPx anchor, PointPx cursor) noexcept;
RectPx Intersect(RectPx first, RectPx second) noexcept;
RectPx Unite(RectPx first, RectPx second) noexcept;
RectPx Offset(RectPx rect, int x, int y) noexcept;
/// Map image bounds to display pixels, rounding outward to retain border pixels.
RectPx ScaleBounds(RectPx rect, float scale) noexcept;
/// Map a screen point back to the image pixel under the cursor.
PointPx ScreenToImage(PointPx screen, PointPx origin, float scale) noexcept;
/// Map each overlap to source-local and output-local rectangles; gaps have no tile.
std::vector<TilePlacement> PlanTiles(RectPx selection, std::span<const RectPx> sourceBounds);
/// Check dimensions before allocating a GPU or CPU image.
bool FitsImageLimits(RectPx crop) noexcept;
/// Move or resize a rectangular crop by image pixels within its source.
RectPx NudgeCrop(RectPx crop, PointPx delta, RectPx bounds, bool resize) noexcept;
/// Convert a saved desktop selection to the current snapshot's image coordinates.
std::optional<RectPx> RestoreRegion(RectPx world, RectPx desktopBounds) noexcept;

}
