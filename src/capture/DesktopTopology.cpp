#include "capture/DesktopTopology.h"

#include <dwmapi.h>
#include <shellscalingapi.h>

#include <string_view>

namespace screenshot {
namespace {

RectPx ToPixels(const RECT& rect) noexcept {
    return {rect.left, rect.top, rect.right, rect.bottom};
}

BOOL CALLBACK AppendMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM context) {
    auto& topology = *reinterpret_cast<DesktopTopology*>(context);
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(monitor, &info)) {
        UINT dpiX{96};
        UINT dpiY{96};
        GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
        const auto bounds = ToPixels(info.rcMonitor);
        topology.monitors.push_back({monitor, bounds, dpiX});
        topology.bounds = Unite(topology.bounds, bounds);
    }
    return TRUE;
}

BOOL CALLBACK AppendWindow(HWND window, LPARAM context) {
    if (const auto candidate = ReadWindowCandidate(window)) {
        reinterpret_cast<DesktopTopology*>(context)->windows.push_back(*candidate);
    }
    return TRUE;
}

}

std::optional<WindowCandidate> ReadWindowCandidate(HWND window) {
    DWORD process{};
    const auto thread = GetWindowThreadProcessId(window, &process);
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (!thread || process == GetCurrentProcessId() || !IsWindowVisible(window) ||
        IsIconic(window) || (style & WS_EX_TOOLWINDOW)) {
        return std::nullopt;
    }
    wchar_t windowClass[64]{};
    GetClassNameW(window, windowClass, static_cast<int>(std::size(windowClass)));
    const std::wstring_view name(windowClass);
    if (name == L"Progman" || name == L"WorkerW" || name == L"Shell_TrayWnd" ||
        name == L"Shell_SecondaryTrayWnd") {
        return std::nullopt;
    }
    DWORD cloaked{};
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
        return std::nullopt;
    }
    RECT rect{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect))) &&
        !GetWindowRect(window, &rect)) {
        return std::nullopt;
    }
    const RectPx bounds = ToPixels(rect);
    if (bounds.Empty()) {
        return std::nullopt;
    }
    return WindowCandidate{window, process, bounds};
}

DesktopTopology ReadDesktopTopology() {
    DesktopTopology topology;
    EnumDisplayMonitors(nullptr, nullptr, AppendMonitor, reinterpret_cast<LPARAM>(&topology));
    EnumWindows(AppendWindow, reinterpret_cast<LPARAM>(&topology));
    return topology;
}

std::optional<WindowCandidate> FindSnapTarget(std::span<const WindowCandidate> candidates,
                                              PointPx point) noexcept {
    for (const auto& candidate : candidates) {
        if (candidate.bounds.Contains(point)) {
            return candidate;
        }
    }
    return std::nullopt;
}

}
