#include "scroll/ScrollCaptureSession.h"

#include <algorithm>
#include <cstring>

namespace screenshot {

ScrollCaptureSession::ScrollCaptureSession(ScrollDirection direction)
    : stitcher_(direction), store_(std::make_shared<ScrollTileStore>(direction)) {}

ScrollUpdate ScrollCaptureSession::Push(CpuImage viewport) {
    const auto match = stitcher_.Inspect(viewport);
    HRESULT result = S_OK;
    if (match.kind == StitchKind::Appended) {
        result = store_->Append(viewport, match.sourceStart, match.replaceTail);
        if (SUCCEEDED(result)) stitcher_.Accept(std::move(viewport));
    }
    return {match.kind, store_->Bounds(), result};
}

CpuImage ScrollCaptureSession::Preview(int width, int height) const {
    const auto bounds = store_->Bounds();
    if (bounds.Empty() || width < 1 || height < 1) return {};
    const auto scale = std::min(static_cast<double>(width) / bounds.Width(),
                                static_cast<double>(height) / bounds.Height());
    auto preview = CpuImage::Allocate(std::max(1, static_cast<int>(scale * bounds.Width())),
                                      std::max(1, static_cast<int>(scale * bounds.Height())));
    std::vector<std::byte> row(static_cast<size_t>(bounds.Width()) * 4);
    for (int y = 0; y < preview.height; ++y) {
        const auto sourceY = static_cast<uint32_t>(static_cast<int64_t>(y) * bounds.Height() / preview.height);
        if (FAILED(store_->ReadRows(bounds, sourceY, 1, row))) return {};
        for (int x = 0; x < preview.width; ++x) {
            const auto sourceX = static_cast<size_t>(x) * bounds.Width() / preview.width;
            std::memcpy(preview.bytes.data() + y * preview.stride + x * 4, row.data() + sourceX * 4, 4);
        }
    }
    return preview;
}

RectPx ScrollCaptureSession::Trim(RectPx bounds, ScrollDirection direction, int leading, int trailing) noexcept {
    if (bounds.Empty()) return {};
    if (direction == ScrollDirection::Vertical) {
        bounds.top += std::clamp(leading, 0, bounds.Height() - 1);
        bounds.bottom -= std::clamp(trailing, 0, bounds.Height() - 1);
    } else {
        bounds.left += std::clamp(leading, 0, bounds.Width() - 1);
        bounds.right -= std::clamp(trailing, 0, bounds.Width() - 1);
    }
    return bounds;
}

}
