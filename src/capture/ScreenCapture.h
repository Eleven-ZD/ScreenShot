#pragma once

#include "capture/DesktopTopology.h"
#include "core/Result.h"
#include "graphics/GraphicsWorker.h"

#include <atomic>

namespace screenshot {

struct CaptureRequest {
    std::vector<MonitorInfo> monitors;
    std::optional<WindowCandidate> window;
};

struct CapturedTile {
    RectPx bounds;
    winrt::com_ptr<ID3D11Texture2D> texture;
    DXGI_FORMAT format{};
    float sdrWhiteNits{80.0f};
    int64_t timestamp100ns{};
    HMONITOR monitor{};
};

/// Owns copies of the captured textures independently of WGC frame pools.
struct CaptureSnapshot {
    uint64_t sessionId{};
    uint64_t deviceGeneration{};
    RectPx bounds;
    std::vector<CapturedTile> tiles;
};

using CaptureCompletion = std::function<void(Result<CaptureSnapshot>)>;

class ScreenCapture {
public:
    explicit ScreenCapture(GraphicsWorker& graphics) : graphics_(graphics) {}

    /// Queue one frame per target. Completion runs on the graphics worker.
    void TakeSnapshot(uint64_t sessionId, CaptureRequest request, CaptureCompletion ready);
    /// Signal cancellation for the matching request from the UI thread.
    void Cancel(uint64_t sessionId) noexcept;

private:
    GraphicsWorker& graphics_;
    std::shared_ptr<std::atomic_bool> cancellation_;
    uint64_t sessionId_{};
};

}
