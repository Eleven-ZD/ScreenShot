#pragma once

#include "capture/ScreenCapture.h"
#include "editor/SelectionMask.h"

namespace screenshot {

struct LiveCaptureRequest {
    MonitorInfo monitor;
    RectPx region;
    bool includeCursor{};
};

struct LiveFrame {
    uint64_t session{};
    uint64_t generation{};
    CapturedTile pixels;
};

using LiveFrameCallback = std::function<void(GraphicsDevice&, LiveFrame)>;
using LiveCaptureEnd = std::function<void(HRESULT)>;

/// Continuous WGC source. All callbacks execute on the graphics thread.
class LiveCapture {
public:
    explicit LiveCapture(GraphicsWorker& graphics) : graphics_(graphics) {}
    ~LiveCapture();
    void Start(uint64_t id, LiveCaptureRequest request, LiveFrameCallback onFrame, LiveCaptureEnd onEnd);
    void Stop(uint64_t id) noexcept;

private:
    struct State;
    GraphicsWorker& graphics_;
    std::shared_ptr<State> state_;
};

Result<LiveCaptureRequest> MakeLiveRequest(const DesktopTopology& desktop, RectPx region, const SelectionMask* mask);

}
