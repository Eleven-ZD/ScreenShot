#include "scroll/ScrollCaptureSession.h"

#include <algorithm>
#include <cstring>

namespace screenshot {

ScrollCaptureSession::ScrollCaptureSession(ScrollDirection direction)
    : direction_(direction), stitcher_(direction), store_(std::make_shared<ScrollTileStore>(direction)) {}

ScrollUpdate ScrollCaptureSession::Push(CpuImage viewport) {
    const auto match = stitcher_.Inspect(viewport);
    const auto bounds = store_->Bounds();
    if (match.kind != StitchKind::Appended) return {match.kind, bounds, S_OK, viewport_};
    const bool vertical = direction_ == ScrollDirection::Vertical;
    const auto start = static_cast<int64_t>(vertical ? viewport_.top : viewport_.left) + match.shift;
    const int extent = vertical ? viewport.height : viewport.width;
    const auto end = start + extent;
    if (start < INT_MIN || end > INT_MAX) return {match.kind, bounds, E_INVALIDARG, viewport_};

    auto kind = match.kind;
    HRESULT result = S_OK;
    const int savedStart = vertical ? bounds.top : bounds.left;
    const int savedEnd = vertical ? bounds.bottom : bounds.right;
    if (start < savedStart) {
        const auto added = static_cast<int>(savedStart - start);
        result = store_->Prepend(viewport, added + match.fixedLeading, match.fixedLeading);
    } else if (end > savedEnd) {
        const auto added = static_cast<int>(end - savedEnd);
        result = store_->Append(viewport, extent - added - match.fixedTrailing, match.fixedTrailing);
    } else kind = StitchKind::Revisited;

    if (SUCCEEDED(result)) {
        viewport_ = vertical ? RectPx{0, static_cast<int>(start), viewport.width, static_cast<int>(end)}
                             : RectPx{static_cast<int>(start), 0, static_cast<int>(end), viewport.height};
        stitcher_.Accept(std::move(viewport));
    }
    return {kind, store_->Bounds(), result, viewport_};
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
