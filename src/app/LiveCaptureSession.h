#pragma once

#include "capture/LiveCapture.h"
#include "recording/RecordingSession.h"
#include "scroll/ScrollCaptureSession.h"
#include "ui/LiveCaptureControls.h"

namespace screenshot {

/// A single slot prevents pending frames from accumulating behind the consumer.
struct LiveFrameSlot {
    std::optional<std::pair<int64_t, CpuImage>> pending;
    void Publish(int64_t stamp, CpuImage image) { pending.emplace(stamp, std::move(image)); }
};
inline bool MarkLiveEnd(std::optional<HRESULT>& state, HRESULT status) noexcept {
    if (state) return false;
    state = status;
    return true;
}

struct CompletedScroll {
    std::shared_ptr<ScrollTileStore> store;
    RectPx crop;
};

using LiveOutcome = std::variant<std::monostate, CompletedScroll, RecordingArtifact, Failure>;

/// The UI owns mode and input; a consumer worker owns stitching or encoding.
class LiveCaptureSession {
public:
    using Post = std::function<bool(std::function<void()>)>;
    using Completion = std::function<void(uint64_t, LiveOutcome)>;
    static constexpr UINT_PTR AutoTimer = 19;

    LiveCaptureSession(HINSTANCE instance, HWND owner, GraphicsWorker& graphics, Post post);
    ~LiveCaptureSession();
    HRESULT Start(uint64_t id, LiveMode mode, LiveCaptureRequest request, ScrollDirection direction,
                  RecordingOptions options, Completion completed);
    bool ReadyToRecord() const noexcept;
    void BeginRecording();
    void Finish();
    void Cancel() noexcept;
    void RequestCancel();
    bool CanControl() const noexcept { return current_ && !ending_ && !confirmingCancel_; }
    void OnTimer();
    bool Active() const noexcept { return current_ != nullptr; }
    void Reset();

private:
    struct State;
    void StartCapture();
    void AutoToggle(int direction);
    void StopAuto();
    void ScrollStatus(ScrollUpdate update, std::shared_ptr<const CpuImage> preview);
    HWND owner_;
    LiveCapture stream_;
    LiveCaptureControls controls_;
    Post post_;
    std::shared_ptr<State> current_;
    std::thread worker_;
    LiveCaptureRequest request_;
    HWND scrollWindow_{};
    bool ending_{};
    bool confirmingCancel_{};
    int autoDirection_{};
    bool waiting_{};
    uint64_t sentAt_{};
    unsigned quiet_{};
};

}
