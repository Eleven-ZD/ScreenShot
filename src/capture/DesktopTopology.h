#pragma once

#include "core/Geometry.h"

#include <windows.h>

#include <optional>

namespace screenshot {

struct MonitorInfo {
    HMONITOR handle{};
    RectPx bounds;
    UINT dpi{96};
};

struct WindowCandidate {
    HWND handle{};
    DWORD process{};
    RectPx bounds;
};

struct DesktopTopology {
    RectPx bounds;
    std::vector<MonitorInfo> monitors;
    std::vector<WindowCandidate> windows;
};

/// Enumerate displays and visible windows before showing screenshot overlays.
DesktopTopology ReadDesktopTopology();
/// Validate that a window is eligible for independent capture or snapping.
std::optional<WindowCandidate> ReadWindowCandidate(HWND window);
/// Return the frontmost eligible window containing the cursor.
std::optional<WindowCandidate> FindSnapTarget(std::span<const WindowCandidate> frontToBack,
                                              PointPx point) noexcept;

}
