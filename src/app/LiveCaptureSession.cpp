#include "app/LiveCaptureSession.h"

#include "app/Settings.h"
#include "graphics/ImageRenderer.h"
#include <algorithm>
#include <chrono>

namespace screenshot {

struct LiveCaptureSession::State {
    struct RecordingChange {
        LiveControl action;
        bool enabled;
        int64_t timestamp;
    };
    uint64_t id{};
    LiveMode mode{};
    ScrollDirection direction{};
    RecordingOptions options;
    Completion completed;
    std::atomic_bool discard{};
    std::atomic_bool released{};
    std::mutex mutex;
    std::condition_variable ready;
    LiveFrameSlot latest;
    std::optional<HRESULT> end;
    std::deque<RecordingChange> recordingChanges;
    std::atomic_bool paused{};
    bool muted{};
    std::atomic<int> leading{};
    std::atomic<int> trailing{};
    int64_t lastQpc{};
    int64_t nextFrameQpc{};

    void Terminal(HRESULT status) {
        const std::scoped_lock lock(mutex);
        if (MarkLiveEnd(end, status)) ready.notify_one();
    }

    void Accept(GraphicsDevice& graphics, LiveFrame frame) {
        if (discard || released || paused || frame.session != id) return;
        const auto stamp = frame.pixels.timestamp100ns;
        if (mode == LiveMode::Scroll) {
            if (lastQpc && stamp >= lastQpc && stamp - lastQpc < 900000) return;
        } else {
            const int64_t interval = 10000000 / std::clamp(options.fps, 1u, 60u);
            if (!nextFrameQpc || stamp < lastQpc || frame.regionMoved) nextFrameQpc = stamp;
            // Advance the output cadence independently of the display refresh phase.
            const auto lateness = stamp - nextFrameQpc;
            if (lateness < -interval / 8) return;
            nextFrameQpc += (std::max<int64_t>(0, lateness) / interval + 1) * interval;
        }
        lastQpc = stamp;
        const auto bounds = frame.pixels.bounds;
        ImageSource source = std::make_shared<const CaptureSnapshot>(CaptureSnapshot{
            id, frame.generation, bounds, {std::move(frame.pixels)}});
        auto read = ImageRenderer(graphics).DetachBase(source, bounds);
        if (auto* image = std::get_if<CpuImage>(&read)) {
            const std::scoped_lock lock(mutex);
            if (end || paused) return;
            latest.Publish(stamp, std::move(*image));
            ready.notify_one();
        } else Terminal(std::get<Failure>(read).code);
    }
};

LiveCaptureSession::LiveCaptureSession(HINSTANCE instance, HWND owner, GraphicsWorker& graphics, Post post)
    : owner_(owner), stream_(graphics), controls_(instance, owner), post_(std::move(post)) {}

LiveCaptureSession::~LiveCaptureSession() { Reset(); }

HRESULT LiveCaptureSession::Start(uint64_t id, LiveMode mode, LiveCaptureRequest request, ScrollDirection direction,
                                  RecordingOptions options, Completion completed) {
    Reset();
    request_ = request;
    request_.movableRegion = mode == LiveMode::Record;
    const POINT aim{(request.region.left + request.region.right) / 2, (request.region.top + request.region.bottom) / 2};
    scrollWindow_ = GetAncestor(WindowFromPoint(aim), GA_ROOT);
    current_ = std::make_shared<State>();
    const auto state = current_;
    state->id = id;
    state->mode = mode;
    state->direction = direction;
    state->options = options;
    state->completed = std::move(completed);
    const auto control = controls_.Show(mode, request, direction, options,
        [this, weak = std::weak_ptr<State>(state)](LiveControl action, int first, int last) {
            if (action == LiveControl::SetFrameRate) {
                const auto active = weak.lock();
                const auto fps = static_cast<unsigned>(first);
                if (active && active == current_ && ReadyToRecord() &&
                    std::ranges::find(RecordingFrameRates, fps) != RecordingFrameRates.end()) {
                    active->options.fps = fps;
                }
                return;
            }
            post_([this, weak, action, first, last] {
                const auto active = weak.lock();
                if (!active || active != current_ || !CanControl()) return;
                if (action == LiveControl::Cancel) RequestCancel();
                if (action == LiveControl::StartRecording) BeginRecording();
                if (action == LiveControl::ToggleAuto) AutoToggle(first);
                if (action == LiveControl::TogglePause || action == LiveControl::ToggleMute) {
                    if (active->mode != LiveMode::Record || !worker_.joinable()) return;
                    const bool pause = action == LiveControl::TogglePause;
                    const auto timestamp = MediaClockNow();
                    const bool enabled = pause ? !active->paused.load() : !active->muted;
                    {
                        const std::scoped_lock lock(active->mutex);
                        if (pause) {
                            active->paused = enabled;
                            active->latest.pending.reset();
                        } else active->muted = enabled;
                        active->recordingChanges.push_back({action, enabled, timestamp});
                        active->ready.notify_one();
                    }
                    if (pause) {
                        controls_.SetPaused(enabled);
                        if (!enabled) stream_.MoveRegion(active->id, request_.region, timestamp);
                    }
                    else controls_.SetMuted(enabled);
                }
                if (action == LiveControl::Complete) {
                    active->leading = first;
                    active->trailing = last;
                    Finish();
                }
            });
        }, [this, weak = std::weak_ptr<State>(state)](RectPx region) {
            const auto active = weak.lock();
            if (!active || active != current_ || !CanControl() || active->mode != LiveMode::Record ||
                region.Empty() || Intersect(request_.monitor.bounds, region) != region) return false;
            const bool resized = region.Width() != request_.region.Width() || region.Height() != request_.region.Height();
            if (resized && !ReadyToRecord()) return false;
            request_.region = region;
            if (worker_.joinable()) stream_.MoveRegion(active->id, region, MediaClockNow());
            else if (resized) active->options.size = RecordingExtent(region);
            return true;
        });
    if (FAILED(control)) { current_.reset(); return control; }
    if (mode == LiveMode::Scroll) StartCapture();
    return control;
}

bool LiveCaptureSession::ReadyToRecord() const noexcept {
    return CanControl() && current_->mode == LiveMode::Record && !worker_.joinable();
}

void LiveCaptureSession::BeginRecording() {
    if (!ReadyToRecord()) return;
    controls_.BeginRecording();
    StartCapture();
}

void LiveCaptureSession::StartCapture() {
    const auto state = current_;
    worker_ = std::thread([this, state] {
        const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LiveOutcome result;
        try {
            if (FAILED(apartment)) winrt::throw_hresult(apartment);
            std::optional<ScrollCaptureSession> scroll;
            std::optional<RecordingSession> recorder;
            if (state->mode == LiveMode::Scroll) scroll.emplace(state->direction);
            else recorder.emplace(state->options);
            auto previewAt = std::chrono::steady_clock::now() - std::chrono::seconds(1);
            RectPx previewBounds;
            HRESULT status = S_OK;
            bool clockStarted = false;
            for (;;) {
                std::optional<std::pair<int64_t, CpuImage>> frame;
                std::optional<HRESULT> end;
                std::deque<State::RecordingChange> changes;
                {
                    std::unique_lock lock(state->mutex);
                    if (recorder) state->ready.wait_for(lock, std::chrono::milliseconds(16),
                        [&] { return state->latest.pending || state->end || !state->recordingChanges.empty(); });
                    else state->ready.wait(lock, [&] { return state->latest.pending || state->end; });
                    frame.swap(state->latest.pending);
                    end = state->end;
                    changes.swap(state->recordingChanges);
                }
                if (state->discard) break;
                if (scroll && frame) {
                    const auto progress = scroll->Push(std::move(frame->second));
                    std::shared_ptr<const CpuImage> preview;
                    const auto now = std::chrono::steady_clock::now();
                    if (progress.bounds != previewBounds && now - previewAt >= std::chrono::milliseconds(220)) {
                        auto image = scroll->Preview(360, 420);
                        if (image.Valid()) {
                            preview = std::make_shared<const CpuImage>(std::move(image));
                            previewBounds = progress.bounds;
                        }
                        previewAt = now;
                    }
                    post_([this, weak = std::weak_ptr<State>(state), progress, preview = std::move(preview)] {
                        if (const auto active = weak.lock(); active && current_ == active) ScrollStatus(progress, preview);
                    });
                }
                if (recorder) {
                    for (const auto change : changes) {
                        if (change.action == LiveControl::TogglePause) recorder->SetPaused(change.enabled, change.timestamp);
                        else recorder->SetMuted(change.enabled);
                    }
                    if (frame && !recorder->Paused()) {
                        const auto arrived = GetTickCount64();
                        status = recorder->Receive(std::move(frame->second), frame->first);
                        if (!clockStarted && SUCCEEDED(status)) {
                            clockStarted = true;
                            post_([this, weak = std::weak_ptr<State>(state), arrived] {
                                if (const auto active = weak.lock(); active && active == current_ && !ending_) {
                                    controls_.StartClock(arrived);
                                }
                            });
                        }
                    }
                    if (SUCCEEDED(status) && !recorder->Paused()) status = recorder->Pump(MediaClockNow());
                    if (FAILED(status)) break;
                }
                if (end) { status = *end; break; }
            }
            if (!state->discard) {
                if (scroll) {
                    const auto store = scroll->Finish();
                    const auto crop = ScrollCaptureSession::Trim(store->Bounds(), state->direction, state->leading, state->trailing);
                    if (!crop.Empty()) result = CompletedScroll{store, crop};
                    else result = Failure{FAILED(status) ? status : E_FAIL, L"长截图没有取得有效画面。"};
                } else {
                    auto artifact = recorder->Stop(MediaClockNow());
                    if (auto* media = std::get_if<RecordingArtifact>(&artifact)) {
                        media->incomplete |= FAILED(status);
                        result = *media;
                    } else result = std::get<Failure>(std::move(artifact));
                }
            }
        } catch (const winrt::hresult_error& error) {
            result = Failure{error.code(), L"连续采集无法完成。"};
        } catch (...) {
            result = Failure{E_FAIL, L"连续采集无法完成。"};
        }
        state->released = true;
        if (SUCCEEDED(apartment)) CoUninitialize();
        post_([callback = std::move(state->completed), id = state->id, result = std::move(result)]() mutable {
            callback(id, std::move(result));
        });
    });
    stream_.Start(state->id, request_, [state](GraphicsDevice& graphics, LiveFrame frame) {
        state->Accept(graphics, std::move(frame));
    }, [state](HRESULT status) { state->Terminal(status); });
}

void LiveCaptureSession::Finish() {
    if (!CanControl() || !worker_.joinable()) return;
    ending_ = true;
    StopAuto();
    controls_.SetEnding(L"正在收尾，请等待结果…");
    stream_.Stop(current_->id);
}

void LiveCaptureSession::Cancel() noexcept {
    if (!current_) return;
    ending_ = true;
    current_->discard = true;
    StopAuto();
    controls_.SetEnding(L"正在取消，将返回截图编辑…");
    stream_.Stop(current_->id);
    current_->Terminal(E_ABORT);
}

/// Confirm user-requested cancellation without affecting shutdown.
void LiveCaptureSession::RequestCancel() {
    if (!CanControl()) return;
    const auto active = current_;
    if (ReadyToRecord()) {
        const auto completed = std::move(active->completed);
        Cancel();
        completed(active->id, {});
        return;
    }
    const auto foreground = GetForegroundWindow();
    const auto parent = GetWindowThreadProcessId(foreground, nullptr) == GetCurrentThreadId() ? foreground : owner_;
    confirmingCancel_ = true;
    const auto choice = MessageBoxW(parent, L"取消会丢弃本次采集，并返回原截图编辑。继续？",
                                    L"取消连续采集", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING);
    confirmingCancel_ = false;
    if (choice == IDYES && active == current_ && CanControl()) Cancel();
}

void LiveCaptureSession::Reset() {
    Cancel();
    controls_.Close();
    if (worker_.joinable()) worker_.join();
    current_.reset();
    ending_ = false;
    confirmingCancel_ = false;
}

void LiveCaptureSession::AutoToggle(int direction) {
    if (!current_ || current_->mode != LiveMode::Scroll) return;
    if (autoDirection_ == direction) { StopAuto(); controls_.Update({}); return; }
    autoDirection_ = direction;
    waiting_ = false;
    quiet_ = 0;
    SetTimer(owner_, AutoTimer, 160, nullptr);
    controls_.SetAutoRunning(direction);
    controls_.Update(L"把指针移回选区");
}

void LiveCaptureSession::StopAuto() {
    if (autoDirection_) KillTimer(owner_, AutoTimer);
    autoDirection_ = 0;
    controls_.SetAutoRunning(0);
    waiting_ = false;
    quiet_ = 0;
}

void LiveCaptureSession::OnTimer() {
    if (!autoDirection_) return;
    POINT cursor{};
    GetCursorPos(&cursor);
    if (!request_.region.Contains({cursor.x, cursor.y})) return;
    if (!scrollWindow_ || GetAncestor(WindowFromPoint(cursor), GA_ROOT) != scrollWindow_) {
        StopAuto();
        controls_.Update(L"滚动目标已变化。");
        return;
    }
    const auto now = GetTickCount64();
    if (waiting_ && now - sentAt_ < 750) return;
    if (waiting_ && ++quiet_ >= 3) { StopAuto(); controls_.Update(L"画面未继续滚动。"); return; }
    INPUT wheel{};
    wheel.type = INPUT_MOUSE;
    const bool vertical = current_->direction == ScrollDirection::Vertical;
    wheel.mi.mouseData = static_cast<DWORD>((vertical ? -1 : 1) * autoDirection_ * WHEEL_DELTA);
    wheel.mi.dwFlags = vertical ? MOUSEEVENTF_WHEEL : MOUSEEVENTF_HWHEEL;
    if (SendInput(1, &wheel, sizeof(wheel)) != 1) { StopAuto(); controls_.Update(L"请手动滚动目标窗口。"); return; }
    waiting_ = true;
    sentAt_ = now;
}

void LiveCaptureSession::ScrollStatus(ScrollUpdate update, std::shared_ptr<const CpuImage> preview) {
    if (ending_) return;
    controls_.UpdateScrollPreview(update.bounds, update.viewport, std::move(preview));
    if (FAILED(update.status) || update.kind == StitchKind::Ambiguous || update.kind == StitchKind::NoOverlap) {
        StopAuto();
        controls_.Update(FAILED(update.status) ? L"写入失败" : L"往回滚一点再继续");
        return;
    }
    if (update.kind == StitchKind::Appended || update.kind == StitchKind::Revisited) {
        waiting_ = false;
        quiet_ = 0;
        controls_.Update({});
    }
}

}
