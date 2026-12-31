#include "app/LiveCaptureSession.h"

#include "graphics/ImageRenderer.h"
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

    void Terminal(HRESULT status) {
        const std::scoped_lock lock(mutex);
        if (MarkLiveEnd(end, status)) ready.notify_one();
    }

    void Accept(GraphicsDevice& graphics, LiveFrame frame) {
        if (discard || released || paused || frame.session != id) return;
        const auto stamp = frame.pixels.timestamp100ns;
        const auto interval = mode == LiveMode::Scroll ? 900000 : 290000;
        if (lastQpc && stamp >= lastQpc && stamp - lastQpc < interval) return;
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
    const POINT aim{(request.region.left + request.region.right) / 2, (request.region.top + request.region.bottom) / 2};
    scrollWindow_ = GetAncestor(WindowFromPoint(aim), GA_ROOT);
    current_ = std::make_shared<State>();
    const auto state = current_;
    state->id = id;
    state->mode = mode;
    state->direction = direction;
    state->options = options;
    const auto control = controls_.Show(mode, request, direction == ScrollDirection::Vertical, options,
        [this, weak = std::weak_ptr<State>(state)](LiveControl action, int first, int last) {
            post_([this, weak, action, first, last] {
                const auto active = weak.lock();
                if (!active || active != current_ || !CanControl()) return;
                if (action == LiveControl::Cancel) RequestCancel();
                if (action == LiveControl::ToggleAuto) AutoToggle();
                if (action == LiveControl::TogglePause || action == LiveControl::ToggleMute) {
                    if (active->mode != LiveMode::Record) return;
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
                    if (pause) controls_.SetPaused(enabled);
                    else controls_.SetMuted(enabled);
                }
                if (action == LiveControl::Complete) {
                    active->leading = first;
                    active->trailing = last;
                    Finish();
                }
            });
        });
    if (FAILED(control)) { current_.reset(); return control; }

    worker_ = std::thread([this, state, completed = std::move(completed)]() mutable {
        const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        LiveOutcome result;
        try {
            if (FAILED(apartment)) winrt::throw_hresult(apartment);
            std::optional<ScrollCaptureSession> scroll;
            std::optional<RecordingSession> recorder;
            if (state->mode == LiveMode::Scroll) scroll.emplace(state->direction);
            else recorder.emplace(state->options);
            auto previewAt = std::chrono::steady_clock::now() - std::chrono::seconds(1);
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
                    if (progress.kind == StitchKind::Appended && now - previewAt >= std::chrono::milliseconds(220)) {
                        auto image = scroll->Preview(330, 219);
                        if (image.Valid()) preview = std::make_shared<const CpuImage>(std::move(image));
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
        post_([callback = std::move(completed), id = state->id, result = std::move(result)]() mutable {
            callback(id, std::move(result));
        });
    });
    stream_.Start(id, request, [state](GraphicsDevice& graphics, LiveFrame frame) {
        state->Accept(graphics, std::move(frame));
    }, [state](HRESULT status) { state->Terminal(status); });
    return control;
}

void LiveCaptureSession::Finish() {
    if (!CanControl()) return;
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

void LiveCaptureSession::AutoToggle() {
    if (!current_ || current_->mode != LiveMode::Scroll) return;
    if (auto_) { StopAuto(); controls_.Update(L"已暂停自动滚动。"); return; }
    auto_ = true;
    waiting_ = false;
    quiet_ = 0;
    SetTimer(owner_, AutoTimer, 160, nullptr);
    controls_.SetAutoRunning(true);
    controls_.Update(L"将指针移到原滚动区域。");
}

void LiveCaptureSession::StopAuto() {
    if (auto_) KillTimer(owner_, AutoTimer);
    auto_ = false;
    controls_.SetAutoRunning(false);
    waiting_ = false;
    quiet_ = 0;
}

void LiveCaptureSession::OnTimer() {
    if (!auto_) return;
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
    wheel.mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA);
    wheel.mi.dwFlags = MOUSEEVENTF_WHEEL;
    if (SendInput(1, &wheel, sizeof(wheel)) != 1) { StopAuto(); controls_.Update(L"请手动滚动目标窗口。"); return; }
    waiting_ = true;
    sentAt_ = now;
}

void LiveCaptureSession::ScrollStatus(ScrollUpdate update, std::shared_ptr<const CpuImage> preview) {
    if (ending_) return;
    if (FAILED(update.status) || update.kind == StitchKind::Ambiguous || update.kind == StitchKind::NoOverlap) {
        StopAuto();
        controls_.Update(FAILED(update.status) ? L"写入失败。已保留先前的长图。" :
                                                  L"无法对齐。往回滚一点再继续。", std::move(preview));
        return;
    }
    if (update.kind == StitchKind::Appended) { waiting_ = false; quiet_ = 0; }
    controls_.Update(L"已拼接 " + std::to_wstring(update.bounds.Width()) + L" × " +
                     std::to_wstring(update.bounds.Height()), std::move(preview));
}

}
