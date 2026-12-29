#include "core/Geometry.h"

#include <algorithm>
#include <cmath>

namespace screenshot {

bool RectPx::Contains(PointPx point) const noexcept {
    return point.x >= left && point.x < right && point.y >= top && point.y < bottom;
}

RectPx MakeSelection(PointPx anchor, PointPx cursor) noexcept {
    return {std::min(anchor.x, cursor.x), std::min(anchor.y, cursor.y),
            std::max(anchor.x, cursor.x), std::max(anchor.y, cursor.y)};
}

RectPx Intersect(RectPx first, RectPx second) noexcept {
    RectPx overlap{std::max(first.left, second.left), std::max(first.top, second.top),
                   std::min(first.right, second.right), std::min(first.bottom, second.bottom)};
    return overlap.Empty() ? RectPx{} : overlap;
}

RectPx Unite(RectPx first, RectPx second) noexcept {
    if (first.Empty()) {
        return second;
    }
    if (second.Empty()) {
        return first;
    }
    return {std::min(first.left, second.left), std::min(first.top, second.top),
            std::max(first.right, second.right), std::max(first.bottom, second.bottom)};
}

RectPx Offset(RectPx rect, int x, int y) noexcept {
    return {rect.left + x, rect.top + y, rect.right + x, rect.bottom + y};
}

RectPx ScaleBounds(RectPx rect, float scale) noexcept {
    if (rect.Empty()) {
        return {};
    }
    return {static_cast<int>(std::floor(rect.left * scale)), static_cast<int>(std::floor(rect.top * scale)),
            static_cast<int>(std::ceil(rect.right * scale)), static_cast<int>(std::ceil(rect.bottom * scale))};
}

PointPx ScreenToImage(PointPx screen, PointPx origin, float scale) noexcept {
    return {static_cast<int>(std::floor((screen.x - origin.x) / scale)),
            static_cast<int>(std::floor((screen.y - origin.y) / scale))};
}

std::vector<TilePlacement> PlanTiles(RectPx selection, std::span<const RectPx> sourceBounds) {
    std::vector<TilePlacement> tiles;
    for (size_t index = 0; index < sourceBounds.size(); ++index) {
        const RectPx source = sourceBounds[index];
        const RectPx overlap = Intersect(selection, source);
        if (!overlap.Empty()) {
            tiles.push_back({index, Offset(overlap, -source.left, -source.top),
                             Offset(overlap, -selection.left, -selection.top)});
        }
    }
    return tiles;
}

bool FitsImageLimits(RectPx crop) noexcept {
    const auto width = static_cast<int64_t>(crop.right) - crop.left;
    const auto height = static_cast<int64_t>(crop.bottom) - crop.top;
    return width > 0 && height > 0 && width <= 16384 && height <= 16384 &&
           width * height <= 64ll * 1024 * 1024;
}

}
