#pragma once

#include "core/Geometry.h"
#include "core/Result.h"

namespace screenshot {

/// Image-local selection geometry. Windows use a union; freeform paths use even-odd fill.
class SelectionMask {
public:
    static Result<SelectionMask> FromPath(std::vector<PointPx> points, RectPx imageBounds);
    static SelectionMask FromWindows(std::span<const RectPx> windows, RectPx imageBounds);
    bool Contains(PointPx point) const noexcept;
    SelectionMask Rebase(PointPx origin) const;

    RectPx Bounds() const noexcept { return bounds_; }
    std::span<const PointPx> Path() const noexcept { return path_; }
    std::span<const RectPx> Windows() const noexcept { return windows_; }

private:
    RectPx bounds_;
    std::vector<PointPx> path_;
    std::vector<RectPx> windows_;
};

}
