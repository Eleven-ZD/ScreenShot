#pragma once

#include "scroll/ScrollTileStore.h"

namespace screenshot {

struct ScrollUpdate {
    StitchKind kind;
    RectPx bounds;
    HRESULT status;
    RectPx viewport;
};

/// Commits only matched strips, leaving the last valid result available on errors.
class ScrollCaptureSession {
public:
    explicit ScrollCaptureSession(ScrollDirection direction);
    ScrollUpdate Push(CpuImage viewport);
    std::shared_ptr<ScrollTileStore> Finish() const noexcept { return store_; }
    CpuImage Preview(int width, int height) const;
    static RectPx Trim(RectPx bounds, ScrollDirection direction, int leading, int trailing) noexcept;

private:
    ScrollDirection direction_;
    ScrollStitcher stitcher_;
    std::shared_ptr<ScrollTileStore> store_;
    RectPx viewport_;
};

}
