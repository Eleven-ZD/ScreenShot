#include "editor/SelectionMask.h"

#include <algorithm>

namespace screenshot {

Result<SelectionMask> SelectionMask::FromPath(std::vector<PointPx> points, RectPx imageBounds) {
    points.erase(std::unique(points.begin(), points.end()), points.end());
    if (points.size() < 3) {
        return Failure{E_INVALIDARG, L"自由选区至少需要三个点。"};
    }
    const auto a = points.front();
    const auto b = points[1];
    if (!std::ranges::any_of(points, [a, b](PointPx c) {
        return static_cast<int64_t>(b.x - a.x) * (c.y - a.y) !=
               static_cast<int64_t>(b.y - a.y) * (c.x - a.x);
    })) {
        return Failure{E_INVALIDARG, L"自由选区没有有效面积。"};
    }
    RectPx bounds{a.x, a.y, a.x, a.y};
    for (const auto p : points) {
        bounds.left = std::min(bounds.left, p.x);
        bounds.top = std::min(bounds.top, p.y);
        bounds.right = std::max(bounds.right, p.x);
        bounds.bottom = std::max(bounds.bottom, p.y);
    }
    SelectionMask result;
    result.bounds_ = Intersect(bounds, imageBounds);
    if (result.bounds_.Empty()) {
        return Failure{E_INVALIDARG, L"自由选区超出图像。"};
    }
    result.path_ = std::move(points);
    return result;
}

SelectionMask SelectionMask::FromWindows(std::span<const RectPx> windows, RectPx imageBounds) {
    SelectionMask mask;
    for (const auto rect : windows) {
        const auto clipped = Intersect(rect, imageBounds);
        if (!clipped.Empty()) {
            mask.windows_.push_back(clipped);
            mask.bounds_ = Unite(mask.bounds_, clipped);
        }
    }
    return mask;
}

bool SelectionMask::Contains(PointPx point) const noexcept {
    if (!bounds_.Contains(point)) return false;
    if (path_.empty()) {
        return std::ranges::any_of(windows_, [point](RectPx rect) { return rect.Contains(point); });
    }
    const double x = point.x + 0.5;
    const double y = point.y + 0.5;
    bool inside{};
    PointPx last = path_.back();
    for (const auto next : path_) {
        if ((next.y > y) != (last.y > y) &&
            x < next.x + (last.x - next.x) * (y - next.y) / (last.y - next.y)) {
            inside = !inside;
        }
        last = next;
    }
    return inside;
}

SelectionMask SelectionMask::Rebase(PointPx origin) const {
    SelectionMask result = *this;
    result.bounds_ = Offset(bounds_, -origin.x, -origin.y);
    for (auto& rect : result.windows_) rect = Offset(rect, -origin.x, -origin.y);
    for (auto& p : result.path_) { p.x -= origin.x; p.y -= origin.y; }
    return result;
}

}
