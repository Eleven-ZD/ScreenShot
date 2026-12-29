#include "capture/LiveCapture.h"

namespace screenshot {

Result<LiveCaptureRequest> MakeLiveRequest(const DesktopTopology& desktop, RectPx region, const SelectionMask* mask) {
    if (mask || region.Empty()) return Failure{E_INVALIDARG, L"请选择单个显示器内的矩形区域。"};
    for (const auto& monitor : desktop.monitors) {
        if (Intersect(region, monitor.bounds) == region) return LiveCaptureRequest{monitor, region, false};
    }
    return Failure{E_INVALIDARG, L"长截图和录屏需要在同一显示器内完成。"};
}

}
