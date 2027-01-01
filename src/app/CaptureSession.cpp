#include "app/CaptureSession.h"

#include "app/Settings.h"
#include "io/ImageExport.h"
#include "ui/PinContent.h"
#include "ui/CaptureUiLayout.h"
#include "ui/ContextMenu.h"

#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <numbers>
#include <limits>
#include <utility>

namespace screenshot {
namespace {

constexpr UINT_PTR ClipboardTimer = 17;

/// Resolve the shortcuts shared by selection and editor modes.
std::optional<EditorAction> CaptureShortcut(UINT key, bool shift) noexcept {
    switch (key) {
    case 'C': return EditorAction::Copy;
    case 'S': return shift ? EditorAction::QuickSave : EditorAction::Save;
    case 'O': if (shift) return EditorAction::Recognize; break;
    case 'T': return shift ? EditorAction::RecognizeCopy : EditorAction::Pin;
    }
    return {};
}

/// Map annotation tools to the active toolbar button.
EditorAction ActiveTool(std::optional<AnnotationTool> tool) {
    constexpr std::array actions{EditorAction::Rectangle, EditorAction::Ellipse, EditorAction::Arrow,
        EditorAction::Pen, EditorAction::Highlighter, EditorAction::Text, EditorAction::Number, EditorAction::Mosaic};
    return tool ? actions[static_cast<size_t>(*tool)] : EditorAction::Select;
}

/// Read the editable visual settings from an existing annotation.
AnnotationParameters ParametersOf(const Annotation& mark) noexcept {
    return {mark.color, mark.width, mark.mosaicBlock, mark.stroke, mark.arrowEnds};
}

/// Find the topmost visible annotation at an image-space point.
std::shared_ptr<const Annotation> HitAnnotation(const DocumentView& view, PointPx point) {
    if (!view.crop.Contains(point) || (view.mask && !view.mask->Contains(point))) return {};
    const auto hit = std::ranges::find_if(view.annotations.rbegin(), view.annotations.rend(), [&](const auto& item) {
        const auto box = AnnotationBounds(*item);
        return RectPx{box.left - 5, box.top - 5, box.right + 5, box.bottom + 5}.Contains(point);
    });
    return hit == view.annotations.rend() ? nullptr : *hit;
}

RectPx DragArea(PointPx first, PointPx last, RectPx bounds) {
    auto crop = MakeSelection(first, last);
    ++crop.right;
    ++crop.bottom;
    return Intersect(crop, bounds);
}

/// Detect full-display candidates before exposing them as automatic selections.
bool CoversDisplay(std::span<const MonitorInfo> monitors, RectPx bounds) noexcept {
    return std::ranges::any_of(monitors, [&](const MonitorInfo& monitor) {
        return Intersect(bounds, monitor.bounds) == monitor.bounds;
    });
}

/// Use a small movement threshold to distinguish a click from a region drag.
bool IsSelectionClick(PointPx first, PointPx second) noexcept {
    return std::abs(first.x - second.x) <= 2 && std::abs(first.y - second.y) <= 2;
}

/// Constrain new rectangles, ellipses and arrows while Shift is held.
PointPx SnapAnnotationEnd(AnnotationTool tool, PointPx anchor, PointPx cursor) noexcept {
    const PointPx delta{cursor.x - anchor.x, cursor.y - anchor.y};
    if (tool == AnnotationTool::Rectangle || tool == AnnotationTool::Ellipse) {
        const int side = std::max(std::abs(delta.x), std::abs(delta.y));
        return {anchor.x + (delta.x < 0 ? -side : side), anchor.y + (delta.y < 0 ? -side : side)};
    }
    if (tool == AnnotationTool::Arrow) {
        constexpr double step = std::numbers::pi / 12.0;
        const double angle = std::round(std::atan2(delta.y, delta.x) / step) * step;
        const double length = std::hypot(delta.x, delta.y);
        return {anchor.x + static_cast<int>(std::lround(length * std::cos(angle))),
                anchor.y + static_cast<int>(std::lround(length * std::sin(angle)))};
    }
    return cursor;
}

PointPx CursorPosition() {
    POINT point{};
    GetCursorPos(&point);
    return {point.x, point.y};
}

RectPx MoveCrop(RectPx crop, PointPx delta, RectPx bounds) {
    const int x = std::clamp(delta.x, bounds.left - crop.left, bounds.right - crop.right);
    const int y = std::clamp(delta.y, bounds.top - crop.top, bounds.bottom - crop.bottom);
    return Offset(crop, x, y);
}

RectPx ResizeCrop(RectPx crop, PointPx delta, RectPx bounds, unsigned edges) {
    if (edges & ResizeLeft) crop.left = std::clamp(crop.left + delta.x, bounds.left, crop.right - 1);
    if (edges & ResizeRight) crop.right = std::clamp(crop.right + delta.x, crop.left + 1, bounds.right);
    if (edges & ResizeTop) crop.top = std::clamp(crop.top + delta.y, bounds.top, crop.bottom - 1);
    if (edges & ResizeBottom) crop.bottom = std::clamp(crop.bottom + delta.y, crop.top + 1, bounds.bottom);
    return crop;
}

PointPx AspectSize(double preferredWidth, PointPx limit, PointPx aspect) {
    const double ratio = static_cast<double>(aspect.x) / aspect.y;
    const double width = std::min({preferredWidth, static_cast<double>(limit.x), limit.y * ratio});
    return {std::clamp(static_cast<int>(std::lround(width)), 1, limit.x),
            std::clamp(static_cast<int>(std::lround(width / ratio)), 1, limit.y)};
}

RectPx FitCropAspect(RectPx crop, PointPx aspect) {
    if (crop.Empty() || !aspect.x) return crop;
    const auto size = AspectSize(crop.Width(), {crop.Width(), crop.Height()}, aspect);
    const int x = crop.left + (crop.Width() - size.x) / 2;
    const int y = crop.top + (crop.Height() - size.y) / 2;
    return {x, y, x + size.x, y + size.y};
}

RectPx ResizeCropWithAspect(RectPx crop, PointPx delta, RectPx bounds, unsigned edges, PointPx aspect) {
    const auto target = ResizeCrop(crop, delta, bounds, edges);
    if (!aspect.x || target == crop) return target;
    const bool left = (edges & ResizeLeft) != 0;
    const bool top = (edges & ResizeTop) != 0;
    const bool horizontal = (edges & (ResizeLeft | ResizeRight)) != 0;
    const bool vertical = (edges & (ResizeTop | ResizeBottom)) != 0;
    const int fixedX = left ? crop.right : crop.left;
    const int fixedY = top ? crop.bottom : crop.top;
    const double ratio = static_cast<double>(aspect.x) / aspect.y;
    const bool widthDriven = horizontal && (!vertical ||
        std::abs(target.Width() - crop.Width()) >= std::abs(target.Height() - crop.Height()) * ratio);
    const auto size = AspectSize(widthDriven ? target.Width() : target.Height() * ratio,
        {horizontal ? (left ? fixedX - bounds.left : bounds.right - fixedX) : bounds.Width(),
         vertical ? (top ? fixedY - bounds.top : bounds.bottom - fixedY) : bounds.Height()}, aspect);
    const int x = horizontal ? (left ? fixedX - size.x : fixedX) :
        std::clamp(crop.left + (crop.Width() - size.x) / 2, bounds.left, bounds.right - size.x);
    const int y = vertical ? (top ? fixedY - size.y : fixedY) :
        std::clamp(crop.top + (crop.Height() - size.y) / 2, bounds.top, bounds.bottom - size.y);
    return {x, y, x + size.x, y + size.y};
}

struct SaveTarget {
    std::filesystem::path path;
    ImageFormat format{ImageFormat::Png};
    bool overwrite{};
};

std::optional<SaveTarget> AskSaveTarget(HWND owner, bool pngOnly = false) {
    winrt::com_ptr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.put())))) {
        return std::nullopt;
    }
    constexpr COMDLG_FILTERSPEC filters[] = {{L"PNG 图片", L"*.png"}, {L"JPEG 图片", L"*.jpg;*.jpeg"}};
    dialog->SetFileTypes(pngOnly ? 1 : 2, filters);
    dialog->SetFileTypeIndex(1);
    dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    dialog->SetFileName(L"Screenshot");
    if (FAILED(dialog->Show(owner))) {
        return std::nullopt;
    }
    winrt::com_ptr<IShellItem> item;
    PWSTR raw{};
    if (FAILED(dialog->GetResult(item.put())) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw))) {
        return std::nullopt;
    }
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(raw, CoTaskMemFree);
    UINT index = 1;
    dialog->GetFileTypeIndex(&index);
    SaveTarget result{raw, index == 2 ? ImageFormat::Jpeg : ImageFormat::Png, false};
    auto extension = result.path.extension().wstring();
    std::ranges::transform(extension, extension.begin(), [](wchar_t letter) { return static_cast<wchar_t>(towlower(letter)); });
    if (result.format == ImageFormat::Png && extension != L".png") {
        result.path.replace_extension(L".png");
    }
    if (result.format == ImageFormat::Jpeg && extension != L".jpg" && extension != L".jpeg") {
        result.path.replace_extension(L".jpg");
    }
    if (GetFileAttributesW(result.path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (MessageBoxW(owner, L"同名文件已经存在。是否替换？", L"保存截图",
                        MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) {
            return std::nullopt;
        }
        result.overwrite = true;
    }
    return result;
}

}

class CaptureSession::IoWorker {
public:
    ~IoWorker() {
        {
            const std::scoped_lock lock(mutex_);
            stopping_ = true;
        }
        ready_.notify_one();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    void Post(std::function<void()> job, std::function<void()> failed) {
        const std::scoped_lock lock(mutex_);
        if (!thread_.joinable()) {
            thread_ = std::thread([this] { Run(); });
        }
        jobs_.push_back({std::move(job), std::move(failed)});
        ready_.notify_one();
    }

private:
    void Run() {
        winrt::init_apartment();
        std::unique_lock lock(mutex_);
        for (;;) {
            ready_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (jobs_.empty()) {
                break;
            }
            auto job = std::move(jobs_.front());
            jobs_.pop_front();
            lock.unlock();
            try {
                job.run();
            } catch (...) {
                job.failed();
            }
            lock.lock();
        }
        lock.unlock();
        winrt::uninit_apartment();
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    struct Job {
        std::function<void()> run;
        std::function<void()> failed;
    };
    std::deque<Job> jobs_;
    std::thread thread_;
    bool stopping_{};
};

CaptureSession::CaptureSession(HINSTANCE instance, HWND owner, bool measure, UiPost post,
                               std::function<void(const std::wstring&)> notice,
                               std::function<Settings()> settings, std::function<bool(bool)> setRecognitionCopy,
                               std::function<bool(std::optional<CaptureAppearance>)> saveCaptureAppearance)
    : instance_(instance), owner_(owner), measure_(measure), post_(std::move(post)),
      notice_(std::move(notice)), settings_(std::move(settings)), setRecognitionCopy_(std::move(setRecognitionCopy)),
      saveCaptureAppearance_(std::move(saveCaptureAppearance)),
      io_(std::make_unique<IoWorker>()) {}

CaptureSession::~CaptureSession() {
    KillTimer(owner_, ClipboardTimer);
    Cancel();
    live_.reset();
    elementHit_.reset();
    recognition_.reset();
    for (const auto& pin : pins_) {
        pin->Close();
    }
    pins_.clear();
    graphics_.Stop();
    io_.reset();
    if (measure_ && !metrics_.Empty()) {
        const auto config = ResolveSettingsPath(false);
        if (!config.empty()) {
            const auto report = config.parent_path() / (L"capture-metrics-" + std::to_wstring(GetCurrentProcessId()) + L".csv");
            if (SUCCEEDED(metrics_.WriteReport(report))) {
                OutputDebugStringW((L"截图性能记录：" + report.wstring() + L"\n").c_str());
            }
        }
    }
}

bool CaptureSession::AcceptsResult(uint64_t id) const noexcept {
    return AcceptsResult(state_ != State::Idle, sessionId_, id);
}

void CaptureSession::Start(CaptureCommand command, HWND activeWindow) {
    const auto started = CaptureClock();
    if (!CanStart()) {
        return;
    }
    preferences_ = settings_();
    appearance_ = preferences_.captureAppearance.value_or(CaptureAppearance{});
    selection_.Reset(preferences_.selectionMode);
    topology_ = ReadDesktopTopology();
    if (topology_.monitors.empty()) {
        notice_(L"没有可截图的显示器。");
        return;
    }
    std::optional<RectPx> repeat;
    if (command == CaptureCommand::LastRegion) {
        std::vector<std::pair<RectPx, UINT>> monitors;
        for (const auto& monitor : topology_.monitors) monitors.emplace_back(monitor.bounds, monitor.dpi);
        if (lastRegion_ && std::ranges::is_permutation(monitors, lastMonitorLayout_)) {
            repeat = RestoreRegion(*lastRegion_, topology_.bounds);
        }
        if (!repeat) {
            lastRegion_.reset();
            lastMonitorLayout_.clear();
            selection_.Reset(SelectionMode::Rectangle);
            notice_(L"上次截图区域已不可用，请重新框选。");
        }
    }
    copyOnConfirm_ = command == CaptureCommand::RegionCopy;
    rememberRegion_ = command == CaptureCommand::Region || command == CaptureCommand::LastRegion || copyOnConfirm_;
    CaptureRequest request;
    PointPx origin{topology_.bounds.left, topology_.bounds.top};
    if (command == CaptureCommand::ActiveWindow) {
        request.window = ReadWindowCandidate(activeWindow);
        if (!request.window) {
            notice_(L"请先切换到要截图的窗口。");
            return;
        }
        origin = {request.window->bounds.left, request.window->bounds.top};
    } else {
        request.monitors = topology_.monitors;
    }

    const auto id = ++sessionId_;
    state_ = State::Acquiring;
    timing_ = {started, 0, 0};
    capture_.TakeSnapshot(id, std::move(request), [this, id, command, origin, repeat](Result<CaptureSnapshot> result) {
        post_([this, id, command, origin, repeat, result = std::move(result)]() mutable {
            if (!AcceptsResult(id)) {
                return;
            }
            if (const auto* failure = std::get_if<Failure>(&result)) {
                notice_(failure->message);
                Cancel();
                return;
            }
            ImageSource source = std::make_shared<const CaptureSnapshot>(std::get<CaptureSnapshot>(std::move(result)));
            std::optional<DocumentView> initial;
            if (command == CaptureCommand::LastRegion) {
                if (repeat && Intersect(*repeat, ImageBounds(source)) == *repeat) {
                    initial.emplace(DocumentView{source, *repeat, {}});
                }
            } else if (command != CaptureCommand::Region && command != CaptureCommand::RegionCopy) {
                initial.emplace(DocumentView{source, ImageBounds(source), {}});
            }
            confirmInitialCapture_ = initial.has_value();
            ShowSource(std::move(source), origin, std::move(initial));
        });
    });
}

void CaptureSession::ShowSource(ImageSource source, PointPx screenOrigin, std::optional<DocumentView> initial,
                                float viewScale, bool resume) {
    source_ = std::move(source);
    origin_ = screenOrigin;
    viewScale_ = viewScale;
    const auto pointer = CursorPosition();
    cursorScreen_ = pointer;
    cursor_ = ScreenToImage(pointer, origin_, viewScale_);
    const auto id = sessionId_;
    overlay_ = std::make_unique<SelectionOverlay>(instance_, graphics_,
        [this, id](const OverlayEvent& event) {
            post_([this, id, event] { if (AcceptsResult(id)) Interact(event); });
        },
        [this, id](HRESULT status) {
            const auto timestamp = CaptureClock();
            post_([this, id, status, timestamp] { OnPresented(id, status, timestamp); });
        });
    if (FAILED(overlay_->Show(topology_))) {
        notice_(L"无法显示截图选区。");
        Cancel();
        return;
    }
    toolbar_ = std::make_unique<AnnotationToolbar>(instance_, owner_, [this, id](EditorAction action) {
        post_([this, id, action] {
            if (!AcceptsResult(id)) return;
            Edit(tool_ && ActiveTool(tool_) == action ? EditorAction::Select : action);
        });
    }, [this, id](EditorAction action, AnnotationParameters parameters, bool preview) {
        post_([this, id, action, parameters, preview] {
            if (AcceptsResult(id)) ApplyParameters(action, parameters, preview);
        });
    }, [this, id] {
        if (!AcceptsResult(id) || !overlay_ || busy_) return HWND{};
        CommitNudge();
        FocusEditor();
        return overlay_->MenuOwner();
    }, [this, id] {
        if (AcceptsResult(id)) Refresh();
    }, [this, id](CaptureOption option, unsigned choice, bool preview) {
        post_([this, id, option, choice, preview] { if (AcceptsResult(id)) ApplyCaptureOption(option, choice, preview); });
    });
    state_ = State::Selecting;
    if (resume && document_) {
        crop_ = document_->Freeze().crop;
        state_ = State::Editing;
    } else if (initial) {
        if (!editingPin_.expired()) appearance_ = initial->appearance;
        aspect_ = 0;
        BeginEdit(initial->crop, initial->mask, std::move(initial->annotations));
    } else if (selection_.Mode() == SelectionMode::Rectangle) {
        Snap(cursor_);
    }
    Refresh();
}

void CaptureSession::OnPresented(uint64_t id, HRESULT result, int64_t timestamp) {
    if (!AcceptsResult(id)) {
        return;
    }
    if (FAILED(result)) {
        notice_(L"截图覆盖层已失效，请重新截图。");
        Cancel();
        for (const auto& pin : pins_) {
            pin->Refresh();
        }
        return;
    }
    overlay_->EnableInput();
    if (document_) {
        RefreshToolbar();
        Refresh();
    }
    timing_.firstPresent = timestamp;
    timing_.inputReady = CaptureClock();
    if (measure_ && timing_.hotkey) {
        metrics_.Record(timing_);
    }
    if (std::exchange(confirmInitialCapture_, false) && document_) RunAfterCaptureAction();
}

void CaptureSession::Cancel() noexcept {
    capture_.Cancel(sessionId_);
    if (live_ && live_->Active()) live_->Reset();
    if (recognition_) recognition_->Cancel(sessionId_);
    ++sessionId_;
    state_ = State::Idle;
    if (clipboard_ && clipboardSession_) {
        KillTimer(owner_, ClipboardTimer);
        clipboard_.reset();
    }
    if (toolbar_) {
        toolbar_->Close();
    }
    toolbar_.reset();
    overlay_.reset();
    document_.reset();
    appearance_ = {};
    savedAppearance_ = {};
    aspect_ = 0;
    editingPin_.reset();
    source_ = {};
    topology_ = {};
    crop_ = {};
    selection_.Reset();
    selectingGesture_ = false;
    rememberRegion_ = false;
    copyOnConfirm_ = false;
    confirmInitialCapture_ = false;
    colorFormat_ = ColorValueFormat::Hex;
    nudgingAnnotation_ = false;
    nudgeStart_.reset();
    nudgeKeys_ = 0;
    editorStatus_.clear();
    recognitionPending_ = false;
    ClearInlineRecognition();
    parameterPreview_.reset();
    savedRevision_ = 0;
    hitRequest_.reset();
    drag_ = Drag::None;
    tool_.reset();
    toolWheelDelta_ = 0;
    draft_.reset();
    beforeDrag_.reset();
    selected_.reset();
    busy_ = false;
    timing_ = {};
}

void CaptureSession::OnTopologyChanged() {
    lastRegion_.reset();
    lastMonitorLayout_.clear();
    if (state_ != State::Idle) {
        Cancel();
        notice_(L"显示器配置已变化，请重新截图。");
    }
    for (const auto& pin : pins_) {
        pin->Refresh();
    }
}

unsigned CaptureSession::HitCropEdges() const noexcept {
    const auto monitor = std::ranges::find_if(topology_.monitors, [this](const MonitorInfo& item) {
        return item.bounds.Contains(cursorScreen_);
    });
    const auto dpi = monitor == topology_.monitors.end() ? 96 : monitor->dpi;
    const auto displayCrop = Offset(ScaleBounds(crop_, viewScale_), origin_.x, origin_.y);
    return HitResizeEdges(displayCrop, cursorScreen_, dpi, 1.f);
}

void CaptureSession::Interact(const OverlayEvent& event) {
    if (toolbar_ && toolbar_->MenuOpen()) return;
    if (toolbar_ && (event.kind == OverlayEventKind::Press || event.kind == OverlayEventKind::DoubleClick ||
                    event.kind == OverlayEventKind::ContextMenu)) {
        toolbar_->CloseAdjustment();
    }
    if (!busy_ && (event.kind == OverlayEventKind::Press || event.kind == OverlayEventKind::DoubleClick ||
                   event.kind == OverlayEventKind::Move || event.kind == OverlayEventKind::Release)) {
        cursorScreen_ = event.position;
    }
    const auto point = ScreenToImage(event.position, origin_, viewScale_);
    if (inlineRecognition_ && !busy_ && InteractInlineRecognition(event, point)) return;
    switch (event.kind) {
    case OverlayEventKind::ContextMenu:
        if (busy_) break;
        if (!document_) {
            if (!event.keyboard) Key(VK_ESCAPE);
        } else if (drag_ != Drag::None) {
            CancelDrag();
            if (GetCapture() == event.window) ReleaseCapture();
        } else {
            ShowEditMenu(event, point);
        }
        break;
    case OverlayEventKind::Key:
        if (event.key == VK_SHIFT && !busy_ && drag_ == Drag::Shape) Move(cursor_, event.shift);
        else Key(event.key, event.control, event.shift, event.alt);
        break;
    case OverlayEventKind::KeyUp:
        if (event.key == VK_SHIFT && !busy_ && drag_ == Drag::Shape) {
            Move(cursor_, event.shift);
        } else if (event.key == VK_SHIFT && !event.shift && !busy_ && !document_ && preferences_.showMagnifier &&
                   selection_.Mode() == SelectionMode::Rectangle) {
            colorFormat_ = colorFormat_ == ColorValueFormat::Hex ? ColorValueFormat::Rgb : ColorValueFormat::Hex;
            Refresh();
        } else if (event.key >= VK_LEFT && event.key <= VK_DOWN) {
            nudgeKeys_ &= ~(1u << (event.key - VK_LEFT));
            if (!nudgeKeys_) CommitNudge();
        }
        break;
    case OverlayEventKind::LostFocus:
        CommitNudge();
        break;
    case OverlayEventKind::Activated:
        if (!busy_ && toolbar_) toolbar_->KeepAbove(overlay_->Windows());
        break;
    case OverlayEventKind::DoubleClick:
        if (!busy_ && !event.space && EditTextAt(point)) break;
        [[fallthrough]];
    case OverlayEventKind::Press:
        if (!busy_) Press(point, event.position, event.space);
        break;
    case OverlayEventKind::Move:
        if (!busy_) Move(point, event.shift);
        break;
    case OverlayEventKind::Wheel:
        if (tool_ && document_ && !busy_ && drag_ == Drag::None && crop_.Contains(point) &&
            (!document_->Mask() || document_->Mask()->Contains(point))) {
            const int accumulated = toolWheelDelta_ + event.wheelDelta;
            toolWheelDelta_ = accumulated % WHEEL_DELTA;
            AdjustToolSize(accumulated / WHEEL_DELTA);
        }
        break;
    case OverlayEventKind::Release:
        if (!busy_) Release(point, event.shift);
        break;
    case OverlayEventKind::LostCapture:
        if (drag_ != Drag::None) CancelDrag();
        else if (selectingGesture_) {
            selectingGesture_ = false;
            if (selection_.CancelStroke()) Refresh();
        }
        break;
    }
}

void CaptureSession::CancelDrag() {
    drag_ = Drag::None;
    draft_.reset();
    beforeDrag_.reset();
    if (document_) crop_ = document_->Freeze().crop;
    else crop_ = startingCrop_;
    Refresh();
}

/// Confirm when the current version would be lost.
bool CaptureSession::ConfirmDiscard(const wchar_t* message) {
    if (!document_ || (document_->Revision() == savedRevision_ &&
            (document_->Mask() || appearance_ == savedAppearance_))) return true;
    const auto expected = sessionId_;
    const HWND active = GetForegroundWindow();
    const HWND parent = GetWindowThreadProcessId(active, nullptr) == GetCurrentThreadId() ? active : owner_;
    busy_ = true;
    const auto choice = MessageBoxW(parent, message, L"截图工具", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING);
    if (!AcceptsResult(expected)) return false;
    busy_ = false;
    if (choice != IDYES) FocusEditor();
    return choice == IDYES;
}

void CaptureSession::CloseEditor() {
    if (ConfirmDiscard(L"当前截图有未保存的修改。放弃并关闭？")) Cancel();
}

void CaptureSession::ShowEditMenu(const OverlayEvent& event, PointPx imagePoint) {
    if (!toolbar_ || toolbar_->TextOpen()) return;
    CommitNudge();
    auto anchor = event.position;
    if (event.keyboard) {
        const auto rect = Offset(ScaleBounds(crop_, viewScale_), origin_.x, origin_.y);
        anchor = {rect.left + rect.Width() / 2, rect.top + rect.Height() / 2};
        const auto monitor = MonitorFromWindow(event.window, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(monitor, &info)) {
            anchor.x = std::clamp(anchor.x, static_cast<int>(info.rcWork.left), static_cast<int>(info.rcWork.right - 1));
            anchor.y = std::clamp(anchor.y, static_cast<int>(info.rcWork.top), static_cast<int>(info.rcWork.bottom - 1));
        }
    } else if (!inlineRecognition_) {
        cursorScreen_ = event.position;
        cursor_ = imagePoint;
        const auto previous = selected_;
        const auto previousTool = tool_;
        if (const auto shape = HitAnnotation(document_->Freeze(), imagePoint)) {
            selected_ = shape->id;
            tool_.reset();
        } else {
            selected_.reset();
        }
        if (selected_ != previous || tool_ != previousTool) RefreshToolbar();
        Refresh();
    }
    const auto id = [](EditorAction action) { return static_cast<UINT>(action) + 1; };
    const auto show = [&](std::span<const ContextMenuItem> items) {
        const auto expected = sessionId_;
        busy_ = true;
        const auto command = ShowContextMenu(event.window, anchor, items);
        if (!AcceptsResult(expected)) return;
        busy_ = false;
        if (command) Edit(static_cast<EditorAction>(command - 1));
        else FocusEditor();
    };
    if (inlineRecognition_) {
        const ContextMenuItem items[]{
            {id(EditorAction::CopyRecognizedText), textAnchor_ ? L"复制选中文字" : L"复制全部文字", L"Ctrl+C / Enter"},
            {id(EditorAction::SelectRecognizedText), L"全选文字", L"Ctrl+A"},
            {id(EditorAction::ViewRecognizedText), L"查看全文"}, {},
            {id(EditorAction::ExitRecognition), L"返回标注", L"Esc"}
        };
        show(items);
        return;
    }
    const auto selected = SelectedAnnotation();
    std::vector<ContextMenuItem> items{
        {id(EditorAction::Copy), preferences_.keepEditingAfterOutput ? L"复制并继续编辑" : L"复制并结束截图", L"Ctrl+C / Enter"},
        {id(EditorAction::Save), L"另存为", L"Ctrl+S"},
        {id(EditorAction::QuickSave), L"快速保存", L"Ctrl+Shift+S"},
        {id(EditorAction::Pin), editingPin_.expired() ? L"贴图" : L"应用到贴图", L"Ctrl+T"},
        {},
        {id(EditorAction::Undo), L"撤销", L"Ctrl+Z", document_->CanUndo()},
        {id(EditorAction::Redo), L"重做", L"Ctrl+Shift+Z", document_->CanRedo()},
        {id(EditorAction::DuplicateAnnotation), L"复制标注", L"Ctrl+D", selected != nullptr},
        {id(EditorAction::EditAnnotationText), L"编辑文字…", L"F2", selected && selected->tool == AnnotationTool::Text},
        {id(EditorAction::DeleteAnnotation), L"删除标注", L"Delete", selected != nullptr}
    };
    if (editingPin_.expired()) {
        items.emplace_back();
        items.emplace_back(id(EditorAction::Record), L"开始录屏（默认音源）");
        items.emplace_back(id(EditorAction::RecordWithAudio), L"选择音源并录屏…");
    } else {
        items.insert(items.begin() + 4, {id(EditorAction::NewPin), L"另存为新贴图"});
    }
    if (recognitionPending_) items.emplace_back(id(EditorAction::CancelRecognition), L"取消识别");
    items.emplace_back();
    items.emplace_back(id(EditorAction::Close), L"关闭截图");
    show(items);
}

/// Start the gesture picked by the current tool and the pointer's modifier state.
void CaptureSession::Press(PointPx point, PointPx screen, bool moveSelection) {
    CommitNudge();
    parameterPreview_.reset();
    if (toolbar_->TextOpen()) {
        return;
    }
    if (!recognitionPending_) editorStatus_.clear();
    anchor_ = cursor_ = point;
    startingCrop_ = crop_;
    if (!document_) {
        if (selection_.Mode() != SelectionMode::Rectangle) {
            selectingGesture_ = true;
            selection_.Press(point);
            return;
        }
        drag_ = Drag::NewSelection;
        return;
    }
    const auto* mask = document_->Mask();
    const bool inside = crop_.Contains(point) && (!mask || mask->Contains(point));
    edges_ = !mask && !tool_ ? HitCropEdges() : 0;
    if (moveSelection && !mask && inside) {
        drag_ = Drag::MoveCrop;
        Refresh();
        return;
    }
    if (!inside && !edges_) {
        drag_ = Drag::Outside;
        Refresh();
        return;
    }
    if (tool_ && inside) {
        Annotation shape;
        shape.tool = *tool_;
        const auto& parameters = toolParameters_[static_cast<size_t>(*tool_)];
        shape.color = parameters.color;
        shape.width = parameters.width;
        shape.mosaicBlock = parameters.mosaicBlock;
        shape.stroke = parameters.stroke;
        shape.arrowEnds = parameters.arrowEnds;
        shape.points = {point};
        selected_.reset();
        if (shape.tool == AnnotationTool::Number) {
            document_->Add(std::move(shape));
            Refresh();
        } else if (shape.tool == AnnotationTool::Text) {
            toolbar_->ShowText(screen, [this, shape = std::move(shape)](std::wstring content) mutable {
                if (!content.empty()) {
                    shape.text = std::move(content);
                    document_->Add(std::move(shape));
                    Refresh();
                }
                FocusEditor();
            });
        } else {
            draft_ = std::move(shape);
            drag_ = Drag::Shape;
            Refresh();
        }
        return;
    }

    const auto view = document_->Freeze();
    const auto previous = selected_;
    selected_.reset();
    if (edges_) {
        drag_ = Drag::ResizeCrop;
    } else if (const auto selected = tool_ ? nullptr : HitAnnotation(view, point)) {
        selected_ = selected->id;
        beforeDrag_ = *selected;
        draft_ = *beforeDrag_;
        drag_ = Drag::MoveAnnotation;
    } else if (crop_.Contains(point) && !view.mask) {
        drag_ = Drag::MoveCrop;
    }
    if (previous != selected_) RefreshToolbar();
    Refresh();
}

void CaptureSession::Move(PointPx point, bool constrainShape) {
    cursor_ = point;
    if (!document_ && selection_.Mode() != SelectionMode::Rectangle) {
        selection_.Move(point);
        Refresh();
        return;
    }
    const PointPx delta{point.x - anchor_.x, point.y - anchor_.y};
    const auto* mask = document_ ? document_->Mask() : nullptr;
    const RectPx bounds = mask ? mask->Bounds() : ImageBounds(source_);
    switch (drag_) {
    case Drag::NewSelection:
        crop_ = DragArea(anchor_, point, bounds);
        break;
    case Drag::MoveCrop:
        crop_ = MoveCrop(startingCrop_, delta, bounds);
        break;
    case Drag::ResizeCrop:
        crop_ = ResizeCropWithAspect(startingCrop_, delta, bounds, edges_, CaptureAspects[aspect_]);
        if (!FitsImageLimits(DecoratedBounds(crop_, appearance_))) crop_ = startingCrop_;
        break;
    case Drag::Shape:
        if (draft_ && (draft_->tool == AnnotationTool::Pen || draft_->tool == AnnotationTool::Highlighter)) {
            if (draft_->points.back() != point && draft_->points.size() < 16384) {
                draft_->points.push_back(point);
            }
        } else if (draft_) {
            const auto end = constrainShape ? SnapAnnotationEnd(draft_->tool, anchor_, point) : point;
            draft_->points = {anchor_, end};
        }
        break;
    case Drag::MoveAnnotation:
        draft_ = beforeDrag_;
        MoveAnnotation(*draft_, delta);
        break;
    case Drag::Outside:
        break;
    case Drag::None:
        if (!document_) {
            Snap(point);
        }
        break;
    }
    Refresh();
}

/// Exclude windows that cover a complete display from automatic selection.
std::optional<WindowCandidate> CaptureSession::SelectionWindow(PointPx screen) const noexcept {
    if (!std::holds_alternative<std::shared_ptr<const CaptureSnapshot>>(source_)) return {};
    const auto window = FindSnapTarget(topology_.windows, screen);
    if (window && CoversDisplay(topology_.monitors, window->bounds)) return {};
    return window;
}

void CaptureSession::Snap(PointPx point) {
    if (!preferences_.snapToWindows) {
        crop_ = {};
        return;
    }
    const PointPx screen{point.x + origin_.x, point.y + origin_.y};
    const auto window = SelectionWindow(screen);
    if (window && hitRequest_ && hitRequest_->pointer == screen &&
        hitRequest_->window.handle == window->handle) return;
    crop_ = window ? Intersect(Offset(window->bounds, -origin_.x, -origin_.y), ImageBounds(source_)) : RectPx{};
    hitRequest_.reset();
    if (!window) return;
    hitRequest_ = ElementHitRequest{sessionId_, ++hitSequence_, *window, screen};
    if (!elementHit_) elementHit_ = std::make_unique<ElementHitTest>();
    elementHit_->Request(*hitRequest_, [this](ElementHitResult result) {
        post_([this, result = std::move(result)] {
            if (!AcceptsResult(result.request.session) || document_ || drag_ != Drag::None ||
                selection_.Mode() != SelectionMode::Rectangle || !hitRequest_ ||
                !AcceptElementHit(*hitRequest_, result) || !result.bounds) return;
            if (CoversDisplay(topology_.monitors, *result.bounds)) return;
            crop_ = Intersect(Offset(*result.bounds, -origin_.x, -origin_.y), ImageBounds(source_));
            Refresh();
        });
    });
}

void CaptureSession::Release(PointPx point, bool constrainShape) {
    if (!document_ && selection_.Mode() != SelectionMode::Rectangle) {
        if (!selectingGesture_) return;
        selectingGesture_ = false;
        const auto window = SelectionWindow({point.x + origin_.x, point.y + origin_.y});
        if (selection_.Mode() == SelectionMode::MultiWindow && !window && IsSelectionClick(anchor_, point)) {
            Cancel();
            return;
        }
        // A freeform click adds a vertex, even over desktop space.
        selection_.Release(point, window ? Offset(window->bounds, -origin_.x, -origin_.y) : RectPx{});
        Refresh();
        return;
    }
    const auto current = drag_;
    if (current == Drag::None) {
        return;
    }
    const auto candidate = startingCrop_;
    Move(point, constrainShape);
    drag_ = Drag::None;
    if (current == Drag::NewSelection) {
        if (IsSelectionClick(anchor_, point)) {
            if (!candidate.Contains(point)) {
                Cancel();
                return;
            }
            crop_ = candidate;
        }
        ConfirmRegion(crop_);
    } else if (current == Drag::Outside) {
        if (IsSelectionClick(anchor_, point)) {
            CloseEditor();
            return;
        }
    } else if ((current == Drag::MoveCrop || current == Drag::ResizeCrop) && document_) {
        document_->SetCrop(crop_);
        crop_ = document_->Freeze().crop;
    } else if (draft_ && current == Drag::Shape && crop_.Contains(anchor_)) {
        document_->Add(std::move(*draft_));
    } else if (draft_ && selected_ && current == Drag::MoveAnnotation && anchor_ != point) {
        document_->Replace(*selected_, std::move(*draft_));
    }
    draft_.reset();
    beforeDrag_.reset();
    Refresh();
}

void CaptureSession::BeginEdit(RectPx crop, std::shared_ptr<const SelectionMask> mask,
                               std::vector<std::shared_ptr<const Annotation>> initial) {
    if (!FitsImageLimits(crop)) {
        notice_(L"选区为空或过大，请重新框选。");
        return;
    }
    document_ = std::make_unique<AnnotationDocument>(source_, crop, std::move(mask), std::move(initial));
    savedRevision_ = document_->Revision();
    savedAppearance_ = appearance_;
    editorStatus_.clear();
    crop_ = crop;
    state_ = State::Editing;
    if (timing_.inputReady && !copyOnConfirm_) {
        RefreshToolbar();
    }
}

/// Confirm the selection and run the requested action or show the configured after-capture menu.
void CaptureSession::ConfirmRegion(RectPx crop, std::shared_ptr<const SelectionMask> mask,
                                   std::optional<EditorAction> action) {
    if (action && *action != EditorAction::Copy) copyOnConfirm_ = false;
    BeginEdit(crop, std::move(mask));
    Refresh();
    if (!document_) return;
    if (action) Edit(*action);
    else if (copyOnConfirm_) Edit(EditorAction::Copy);
    else RunAfterCaptureAction();
}

void CaptureSession::RunAfterCaptureAction() {
    switch (preferences_.afterCapture) {
    case AfterCaptureMode::Editor: break;
    case AfterCaptureMode::ChooseAction: ShowAfterCaptureMenu(); break;
    case AfterCaptureMode::Copy: Edit(EditorAction::Copy); break;
    case AfterCaptureMode::QuickSave: Edit(EditorAction::QuickSave); break;
    case AfterCaptureMode::Pin: Edit(EditorAction::Pin); break;
    }
}

/// Run an output through the same editor command path used by the toolbar.
void CaptureSession::ShowAfterCaptureMenu() {
    if (!toolbar_) return;
    const auto id = [](EditorAction action) { return static_cast<UINT>(action) + 1; };
    const ContextMenuItem items[]{
        {id(EditorAction::Copy), L"复制截图", L"Ctrl+C"},
        {id(EditorAction::Save), L"另存为…", L"Ctrl+S"},
        {id(EditorAction::QuickSave), L"快速保存", L"Ctrl+Shift+S"},
        {id(EditorAction::Pin), L"贴图到屏幕", L"Ctrl+T"}, {},
        {id(EditorAction::Recognize), L"识别文字", L"Ctrl+Shift+O"},
        {id(EditorAction::Select), L"继续标注"}
    };
    const auto bounds = toolbar_->ScreenBounds();
    const auto cursor = CursorPosition();
    const auto foreground = GetForegroundWindow();
    const auto parent = GetWindowThreadProcessId(foreground, nullptr) == GetCurrentThreadId() ? foreground : owner_;
    busy_ = true;
    const auto expected = sessionId_;
    const auto anchor = bounds ? PointPx{bounds->right, bounds->bottom} : cursor;
    const auto command = ShowContextMenu(parent, anchor, items, {TPM_RIGHTALIGN | TPM_VERTICAL, bounds});
    if (!AcceptsResult(expected)) return;
    busy_ = false;
    if (command) Edit(static_cast<EditorAction>(command - 1));
    else FocusEditor();
}

/// Return to region selection using the current desktop snapshot.
void CaptureSession::Reselect() {
    if (!editingPin_.expired() || !ConfirmDiscard(L"重新框选会放弃当前未保存的修改。继续？")) return;
    CancelRecognition();
    toolbar_->Close();
    document_.reset();
    aspect_ = 0;
    draft_.reset();
    beforeDrag_.reset();
    tool_.reset();
    selected_.reset();
    const bool desktopSource = std::holds_alternative<std::shared_ptr<const CaptureSnapshot>>(source_);
    selection_.Reset(desktopSource ? selection_.Mode() : SelectionMode::Rectangle);
    hitRequest_.reset();
    crop_ = {};
    drag_ = Drag::None;
    edges_ = 0;
    savedRevision_ = 0;
    rememberRegion_ = true;
    editorStatus_.clear();
    state_ = State::Selecting;
    FocusEditor();
    Refresh();
}

/// Restore input after a menu or dialog and correct the toolbar's window order.
void CaptureSession::FocusEditor() {
    if (!overlay_ || busy_ || (toolbar_ && (toolbar_->TextOpen() || toolbar_->MenuOpen()))) return;
    overlay_->Focus();
    if (toolbar_) toolbar_->KeepAbove(overlay_->Windows());
}

/// Look up the current version of the selected mark.
std::shared_ptr<const Annotation> CaptureSession::SelectedAnnotation() const {
    return document_ && selected_ ? document_->Find(*selected_) : nullptr;
}

void CaptureSession::RefreshToolbar() {
    if (toolbar_ && document_) {
        toolbar_->SetActive(inlineRecognition_ ? EditorAction::Recognize : ActiveTool(tool_));
        if (inlineRecognition_) {
            toolbar_->SetParameters(EditorAction::Select);
        } else if (tool_) {
            toolbar_->SetParameters(ActiveTool(tool_), toolParameters_[static_cast<size_t>(*tool_)]);
        } else if (const auto selected = SelectedAnnotation()) {
            toolbar_->SetParameters(ActiveTool(selected->tool), ParametersOf(*selected));
        } else {
            toolbar_->SetParameters(EditorAction::Select);
        }
        toolbar_->Show(Offset(ScaleBounds(crop_, viewScale_), origin_.x, origin_.y),
                       !editingPin_.expired(), preferences_.keepEditingAfterOutput, inlineRecognition_ != nullptr);
        toolbar_->KeepAbove(overlay_->Windows());
    }
}

/// Choose the cursor for the gesture or the part of the selection under the pointer.
LPCWSTR CaptureSession::CursorShape(bool inside, unsigned edges) const noexcept {
    if (busy_) return IDC_WAIT;
    if (!document_) return IDC_CROSS;
    if (edges) {
        const bool horizontal = (edges & (ResizeLeft | ResizeRight)) != 0;
        const bool vertical = (edges & (ResizeTop | ResizeBottom)) != 0;
        if (!vertical) return IDC_SIZEWE;
        if (!horizontal) return IDC_SIZENS;
        const bool backslash = ((edges & ResizeLeft) != 0) == ((edges & ResizeTop) != 0);
        return backslash ? IDC_SIZENWSE : IDC_SIZENESW;
    }
    if (drag_ == Drag::MoveCrop || drag_ == Drag::MoveAnnotation) return IDC_SIZEALL;
    if (drag_ == Drag::Shape) return IDC_CROSS;
    if (!inside) return IDC_ARROW;
    if (tool_) return *tool_ == AnnotationTool::Text ? IDC_IBEAM : IDC_CROSS;
    return document_->Mask() ? IDC_ARROW : IDC_SIZEALL;
}

void CaptureSession::Refresh() {
    if (!overlay_) {
        return;
    }
    OverlayViewState state{};
    state.source = source_;
    state.screenOrigin = origin_;
    state.viewScale = viewScale_;
    state.selection = crop_;
    state.cursor = cursor_;
    state.cursorScreen = cursorScreen_;
    state.magnifier = preferences_.showMagnifier && !document_;
    state.colorFormat = colorFormat_;
    state.borderWidth = 2.f + static_cast<float>(preferences_.selectionBorder);
    if (inlineRecognition_) {
        state.recognizedWords = std::shared_ptr<const std::vector<RecognizedWord>>(inlineRecognition_, &inlineRecognition_->locations);
        state.hoveredWord = hoveredWord_;
        if (textAnchor_ && textEnd_) state.textSelection = std::minmax(*textAnchor_, *textEnd_);
    }
    state.showHints = preferences_.showHints;
    state.status = editorStatus_;
    state.statusHighlighted = !editorStatus_.empty();
    if (state.status.empty() && preferences_.showHints) {
        if (inlineRecognition_) {
            state.status = L"拖动选择文字 · Ctrl+C 复制 · Ctrl+A 全选 · Esc 返回标注";
        } else if (copyOnConfirm_ && !document_) {
            state.status = selection_.Mode() == SelectionMode::Rectangle
                ? L"截图并复制 · 框选区域或点击高亮窗口" : L"截图并复制 · 完成选区后按 Enter";
        } else if (drag_ == Drag::MoveCrop || drag_ == Drag::ResizeCrop) {
            state.status = drag_ == Drag::MoveCrop ? L"正在移动选区 · Esc 取消" : L"正在调整选区 · Esc 取消";
        } else if (document_ && tool_) {
            state.status = *tool_ == AnnotationTool::Text ? L"点击添加文字 · Esc 返回选区工具"
                : *tool_ == AnnotationTool::Number ? L"点击添加序号 · Ctrl+Z 撤销 · Esc 返回选区工具"
                : L"按住左键标注 · Ctrl+Z 撤销 · Esc 返回选区工具";
            if (*tool_ == AnnotationTool::Rectangle || *tool_ == AnnotationTool::Ellipse || *tool_ == AnnotationTool::Arrow) {
                state.status += L" · Shift 对齐";
            }
            state.status += L" · 滚轮或 [ / ] 调大小";
            if (!document_->Mask()) state.status += L" · 空格+拖动选区";
        }
    }
    if (toolbar_) {
        toolbar_->SetHistoryAvailability(document_ && document_->CanUndo(), document_ && document_->CanRedo());
        toolbar_->SetRecognitionPending(recognitionPending_);
        if (document_) {
            const auto world = Offset(ScaleBounds(crop_, viewScale_), origin_.x, origin_.y);
            toolbar_->FollowSelection(world);
            toolbar_->ShowCaptureOptions(document_->Mask() || inlineRecognition_ ? RectPx{} : world,
                {crop_.Width(), crop_.Height()}, appearance_, aspect_, preferences_.captureAppearance.has_value());
        }
        state.toolbarScreen = toolbar_->ScreenBounds();
        state.captureOptionsScreen = toolbar_->CaptureOptionsBounds();
        state.adjustmentScreen = toolbar_->AdjustmentBounds();
    }
    if (!document_) {
        state.mode = selection_.Mode();
        if (state.mode != SelectionMode::Rectangle) {
            state.mask = selection_.Mask(ImageBounds(source_));
            state.selection = state.mask ? state.mask->Bounds() : RectPx{};
            state.magnifier = false;
        }
    }
    if (document_) {
        state.document = document_->Freeze();
        state.document->crop = crop_;
        state.document->appearance = appearance_;
        const bool rectangular = !state.document->mask;
        state.showHandles = rectangular && !tool_ && !inlineRecognition_;
        state.magnifier = preferences_.showMagnifier && rectangular && drag_ == Drag::ResizeCrop;
        if (state.showHandles) {
            if (drag_ == Drag::ResizeCrop) state.hotEdges = edges_;
            else if (drag_ == Drag::None) state.hotEdges = HitCropEdges();
        }
        if (draft_ || parameterPreview_) {
            const auto& displayed = draft_ ? *draft_ : *parameterPreview_;
            const auto preview = std::make_shared<const Annotation>(displayed);
            if (displayed.id) {
                const auto current = std::ranges::find_if(state.document->annotations,
                    [&](const auto& item) { return item->id == displayed.id; });
                if (current != state.document->annotations.end()) *current = preview;
            } else {
                state.document->annotations.push_back(preview);
            }
        }
        if (selected_ && !inlineRecognition_) {
            for (const auto& item : state.document->annotations) {
                if (item->id == *selected_) {
                    state.selectedAnnotation = AnnotationBounds(*item);
                    if (state.status.empty() && preferences_.showHints) {
                        state.status = item->tool == AnnotationTool::Text
                            ? L"双击或 F2 编辑文字 · 方向键移动 · Ctrl+D 复制"
                            : L"方向键移动 · Ctrl+D 复制 · Delete 删除";
                    }
                    break;
                }
            }
        }
    }
    if (state.status.empty() && preferences_.showHints && document_ && !tool_ && !state.document->mask && !selected_) {
        state.status = L"方向键移动 · Shift+方向键缩放 · Ctrl 加快";
    }
    const auto* mask = document_ ? document_->Mask() : nullptr;
    state.dimOutsideSelection = !state.selection.Empty() &&
        (document_ || drag_ == Drag::NewSelection || state.mask);
    const bool inside = crop_.Contains(cursor_) && (!mask || mask->Contains(cursor_));
    const bool movableMark = !busy_ && drag_ == Drag::None && !tool_ && inside && mask &&
        state.document && HitAnnotation(*state.document, cursor_);
    overlay_->SetPointer(inlineRecognition_ && !busy_ ? (hoveredWord_ || draggingText_ ? IDC_IBEAM : IDC_ARROW)
                        : movableMark ? IDC_SIZEALL : CursorShape(inside, state.hotEdges));
    if (!state.selection.Empty()) {
        const auto screen = Offset(ScaleBounds(state.selection, viewScale_), origin_.x, origin_.y);
        const RECT rect{screen.left, screen.top, screen.right, screen.bottom};
        state.infoMonitor = MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST);
    }
    overlay_->Present(std::move(state));
}

/// Move the crosshair before capture or preview a keyboard adjustment in the editor.
bool CaptureSession::Nudge(UINT key, bool control, bool shift) {
    if (key < VK_LEFT || key > VK_DOWN) return false;
    if (document_ && (tool_ || drag_ != Drag::None)) return false;
    if (!document_ && selection_.Mode() != SelectionMode::Rectangle) return false;
    const auto selected = SelectedAnnotation();
    const int step = control || (selected && shift) ? 10 : 1;
    const PointPx delta{key == VK_LEFT ? -step : key == VK_RIGHT ? step : 0,
                        key == VK_UP ? -step : key == VK_DOWN ? step : 0};
    if (!document_) {
        const auto current = CursorPosition();
        if (SetCursorPos(current.x + delta.x, current.y + delta.y)) {
            const auto moved = CursorPosition();
            if (moved != cursorScreen_) {
                cursorScreen_ = moved;
                Move(ScreenToImage(moved, origin_, viewScale_));
            }
        }
        return true;
    }
    if (!selected && document_->Mask()) return false;
    if (selected) {
        const auto& mark = nudgingAnnotation_ ? *draft_ : *selected;
        const auto offset = ConstrainAnnotationOffset(AnnotationBounds(mark), crop_, delta);
        if (offset != PointPx{}) {
            if (!nudgingAnnotation_) draft_ = *selected;
            nudgingAnnotation_ = true;
            nudgeKeys_ |= 1u << (key - VK_LEFT);
            MoveAnnotation(*draft_, offset);
            Refresh();
        }
        return true;
    }
    const auto bounds = ImageBounds(source_);
    const auto updated = shift && aspect_ ? ResizeCropWithAspect(crop_, delta, bounds,
        delta.x ? ResizeRight : ResizeBottom, CaptureAspects[aspect_]) : NudgeCrop(crop_, delta, bounds, shift);
    if (updated != crop_ && FitsImageLimits(DecoratedBounds(updated, appearance_))) {
        if (!nudgeStart_) nudgeStart_ = crop_;
        nudgeKeys_ |= 1u << (key - VK_LEFT);
        crop_ = updated;
        Refresh();
    }
    return true;
}

void CaptureSession::CommitNudge() {
    if (nudgingAnnotation_) {
        const auto original = SelectedAnnotation();
        if (original && draft_->points != original->points) document_->Replace(original->id, std::move(*draft_));
        draft_.reset();
        nudgingAnnotation_ = false;
        nudgeKeys_ = 0;
        Refresh();
    } else if (nudgeStart_) {
        nudgeStart_.reset();
        nudgeKeys_ = 0;
        document_->SetCrop(crop_);
        Refresh();
    }
}

void CaptureSession::Key(UINT key, bool control, bool shift, bool alt) {
    if (toolbar_ && toolbar_->TextOpen()) return;
    if (!busy_ && !control && !shift && !alt && toolbar_ && toolbar_->AdjustmentKey(key)) {
        Refresh();
        return;
    }
    if (key == VK_ESCAPE && !busy_) {
        if (inlineRecognition_) {
            Edit(EditorAction::ExitRecognition);
        } else if (nudgingAnnotation_) {
            draft_.reset();
            nudgingAnnotation_ = false;
            nudgeKeys_ = 0;
            Refresh();
        } else if (nudgeStart_) {
            crop_ = *nudgeStart_;
            nudgeStart_.reset();
            nudgeKeys_ = 0;
            Refresh();
        } else if (drag_ != Drag::None) {
            CancelDrag();
            if (GetCapture()) ReleaseCapture();
        } else if (selectingGesture_) {
            selectingGesture_ = false;
            selection_.CancelStroke();
            if (GetCapture()) ReleaseCapture();
            Refresh();
        } else if (recognitionPending_) CancelRecognition();
        else if (tool_) Edit(EditorAction::Select);
        else if (selected_) {
            selected_.reset();
            RefreshToolbar();
            Refresh();
        } else CloseEditor();
        return;
    }
    if (busy_) {
        return;
    }
    if (alt) return;
    if (inlineRecognition_) {
        if (control && key == 'A') {
            Edit(EditorAction::SelectRecognizedText);
            return;
        }
        if ((control && key == 'C') || key == VK_RETURN) {
            Edit(EditorAction::CopyRecognizedText);
            return;
        }
    }
    if (!control && !shift && (key == 'W' || key == 'A' || key == 'S' || key == 'D')) {
        const auto point = CursorPosition();
        const PointPx delta{(key == 'D') - (key == 'A'), (key == 'S') - (key == 'W')};
        if (SetCursorPos(point.x + delta.x, point.y + delta.y)) {
            cursorScreen_ = CursorPosition();
            const auto imagePoint = ScreenToImage(cursorScreen_, origin_, viewScale_);
            if (inlineRecognition_) {
                InteractInlineRecognition({OverlayEventKind::Move, cursorScreen_}, imagePoint);
            } else {
                Move(imagePoint);
            }
        }
        return;
    }
    if (inlineRecognition_ && key >= VK_LEFT && key <= VK_DOWN) return;
    if (Nudge(key, control, shift)) return;
    CommitNudge();
    const auto shortcut = control ? CaptureShortcut(key, shift) : std::nullopt;
    if (!document_) {
        if (!control && key == 'Z' && selection_.Mode() == SelectionMode::Rectangle) {
            preferences_.showMagnifier = !preferences_.showMagnifier;
            if (preferences_.showHints) editorStatus_ = preferences_.showMagnifier ? L"已开启放大镜" : L"已关闭放大镜";
            Refresh();
            return;
        }
        if (control && !shift && key == 'Z' && selection_.Mode() != SelectionMode::Rectangle) {
            if (selection_.Undo()) {
                selectingGesture_ = false;
                if (GetCapture()) ReleaseCapture();
                Refresh();
            }
            return;
        }
        if (key == VK_TAB && drag_ == Drag::None && !selectingGesture_) {
            selection_.Cycle();
            hitRequest_.reset();
            if (selection_.Mode() == SelectionMode::Rectangle) Snap(cursor_);
            Refresh();
            return;
        }
        if ((shortcut || key == VK_RETURN) && drag_ == Drag::None && !selectingGesture_) {
            if (selection_.Mode() == SelectionMode::Rectangle) {
                if (!crop_.Empty()) ConfirmRegion(crop_, {}, shortcut);
            } else if (auto mask = selection_.Mask(ImageBounds(source_))) {
                const auto bounds = mask->Bounds();
                ConfirmRegion(bounds, std::move(mask), shortcut);
            }
        } else if (!control && key == 'C' && selection_.Mode() == SelectionMode::Rectangle) {
            CopyColor(cursor_);
        }
        return;
    }
    if (shortcut) {
        Edit(*shortcut);
        return;
    }
    if (!control) {
        switch (key) {
        case VK_OEM_4: if (!shift) AdjustToolSize(-1); return;
        case VK_OEM_6: if (!shift) AdjustToolSize(1); return;
        case VK_TAB: if (!inlineRecognition_ && !shift) Edit(EditorAction::Select); return;
        case 'V': Edit(EditorAction::Select); return;
        case 'A': if (shift) Edit(EditorAction::Arrow); return;
        case 'P': Edit(EditorAction::Pen); return;
        case 'H': Edit(EditorAction::Highlighter); return;
        case 'T': Edit(EditorAction::Text); return;
        case 'N': Edit(EditorAction::Number); return;
        case 'M': Edit(EditorAction::Mosaic); return;
        case VK_F2: Edit(EditorAction::EditAnnotationText); return;
        default: break;
        }
    }
    if (key == VK_DELETE && selected_) Edit(EditorAction::DeleteAnnotation);
    if (key == VK_RETURN) Edit(EditorAction::Copy);
    if (control && key == 'D') Edit(EditorAction::DuplicateAnnotation);
    if (control && key == 'Z') Edit(shift ? EditorAction::Redo : EditorAction::Undo);
    if (control && key == 'Y') Edit(EditorAction::Redo);
}

void CaptureSession::Edit(EditorAction action) {
    if (!document_ || busy_ || (toolbar_ && toolbar_->TextOpen())) return;
    if (drag_ != Drag::None) {
        if (action == EditorAction::Undo) {
            CancelDrag();
            if (GetCapture()) ReleaseCapture();
        }
        return;
    }
    if (toolbar_) toolbar_->CloseAdjustment();
    CommitNudge();
    const auto previousTool = tool_;
    parameterPreview_.reset();
    if (recognitionPending_ && action <= EditorAction::Mosaic) CancelRecognition();
    const bool readingAction = action >= EditorAction::CopyRecognizedText && action <= EditorAction::ExitRecognition;
    if (readingAction && !inlineRecognition_) return;
    if (!recognitionPending_) editorStatus_.clear();
    if (!readingAction && inlineRecognition_) {
        ClearInlineRecognition();
        RefreshToolbar();
        Refresh();
    }
    switch (action) {
    case EditorAction::Select: tool_.reset(); break;
    case EditorAction::Rectangle: tool_ = AnnotationTool::Rectangle; break;
    case EditorAction::Ellipse: tool_ = AnnotationTool::Ellipse; break;
    case EditorAction::Arrow: tool_ = AnnotationTool::Arrow; break;
    case EditorAction::Pen: tool_ = AnnotationTool::Pen; break;
    case EditorAction::Highlighter: tool_ = AnnotationTool::Highlighter; break;
    case EditorAction::Text: tool_ = AnnotationTool::Text; break;
    case EditorAction::Number: tool_ = AnnotationTool::Number; break;
    case EditorAction::Mosaic: tool_ = AnnotationTool::Mosaic; break;
    case EditorAction::Undo:
    case EditorAction::Redo: {
        if (!(action == EditorAction::Undo ? document_->Undo() : document_->Redo())) break;
        const bool hadSelection = selected_.has_value();
        if (selected_ && !SelectedAnnotation()) selected_.reset();
        crop_ = document_->Freeze().crop;
        if (hadSelection) RefreshToolbar();
        Refresh();
        break;
    }
    case EditorAction::DeleteAnnotation:
        if (selected_) {
            document_->Remove(*selected_);
            selected_.reset();
            RefreshToolbar();
            Refresh();
        }
        break;
    case EditorAction::DuplicateAnnotation: DuplicateAnnotation(); break;
    case EditorAction::EditAnnotationText: EditAnnotationText(); break;
    case EditorAction::Copy: Submit(Output::Copy, document_->Freeze(), sessionId_); break;
    case EditorAction::Save: Submit(Output::Save, document_->Freeze(), sessionId_); break;
    case EditorAction::QuickSave: Submit(Output::QuickSave, document_->Freeze(), sessionId_); break;
    case EditorAction::Pin: Submit(Output::Pin, document_->Freeze(), sessionId_); break;
    case EditorAction::NewPin: Submit(Output::NewPin, document_->Freeze(), sessionId_); break;
    case EditorAction::CancelRecognition: CancelRecognition(); break;
    case EditorAction::Recognize: RecognizeView(document_->Freeze(), RecognitionKind::Text, sessionId_); break;
    case EditorAction::RecognizeCopy: RecognizeView(document_->Freeze(), RecognitionKind::Text, sessionId_, true); break;
    case EditorAction::ScanCode: RecognizeView(document_->Freeze(), RecognitionKind::Qr, sessionId_); break;
    case EditorAction::CopyRecognizedText:
        CopyRecognizedText();
        break;
    case EditorAction::SelectRecognizedText:
        textAnchor_ = 0;
        textEnd_ = inlineRecognition_->locations.size() - 1;
        Refresh();
        break;
    case EditorAction::ViewRecognizedText:
        ShowRecognitionResult(*inlineRecognition_, sessionId_);
        return;
    case EditorAction::ExitRecognition: {
        const bool releaseMouse = draggingText_;
        ClearInlineRecognition();
        if (releaseMouse && GetCapture()) ReleaseCapture();
        RefreshToolbar();
        Refresh();
        break;
    }
    case EditorAction::Scroll: StartLive(LiveMode::Scroll); return;
    case EditorAction::Record: StartLive(LiveMode::Record); return;
    case EditorAction::RecordWithAudio: StartLive(LiveMode::Record, true); return;
    case EditorAction::Reselect:
        Reselect();
        return;
    case EditorAction::Close:
        CloseEditor();
        return;
    }
    if (overlay_ && previousTool != tool_) {
        toolWheelDelta_ = 0;
        if (tool_) selected_.reset();
        RefreshToolbar();
        Refresh();
    }
    FocusEditor();
}

void CaptureSession::AdjustToolSize(int steps) {
    if (!steps || !tool_ || !document_ || !toolbar_ || busy_ || drag_ != Drag::None || recognitionPending_ ||
        inlineRecognition_ || toolbar_->TextOpen()) return;
    if (const auto parameters = toolbar_->SizeAfterSteps(steps)) {
        if (preferences_.showHints) editorStatus_ = toolbar_->SizeLabel(*parameters);
        ApplyParameters(ActiveTool(tool_), *parameters, false);
    }
}

/// Apply parameters to future strokes or to the mark selected in the editor.
void CaptureSession::ApplyParameters(EditorAction target, AnnotationParameters parameters, bool preview) {
    if (!document_ || busy_ || drag_ != Drag::None || toolbar_->TextOpen() || inlineRecognition_) return;
    CommitNudge();
    if (!preview) parameterPreview_.reset();
    if (tool_) {
        if (ActiveTool(tool_) != target) return;
        if (!preview) toolParameters_[static_cast<size_t>(*tool_)] = parameters;
    } else {
        const auto selected = SelectedAnnotation();
        if (!selected || ActiveTool(selected->tool) != target) return;
        auto updated = *selected;
        updated.color = parameters.color;
        updated.width = parameters.width;
        updated.mosaicBlock = parameters.mosaicBlock;
        updated.stroke = parameters.stroke;
        updated.arrowEnds = parameters.arrowEnds;
        if (preview) parameterPreview_ = std::move(updated);
        else if (ParametersOf(*selected) != parameters) document_->Replace(updated.id, std::move(updated));
    }
    if (!preview) RefreshToolbar();
    Refresh();
    if (!preview) FocusEditor();
}

void CaptureSession::ApplyCaptureOption(CaptureOption option, unsigned choice, bool preview) {
    if (!document_ || document_->Mask() || busy_ || inlineRecognition_ || drag_ != Drag::None) return;
    if (!recognitionPending_) editorStatus_.clear();
    auto updated = appearance_;
    bool remember = preferences_.captureAppearance.has_value();
    switch (option) {
    case CaptureOption::Radius: updated.radius = static_cast<int>(choice); break;
    case CaptureOption::Aspect:
        if (choice != aspect_) {
            aspect_ = choice;
            document_->SetCrop(FitCropAspect(crop_, CaptureAspects[aspect_]));
            crop_ = document_->Freeze().crop;
        }
        break;
    case CaptureOption::Shadow: updated.shadow = choice; break;
    case CaptureOption::Border: updated.border = static_cast<ImageBorder>(choice); break;
    case CaptureOption::BorderWidth:
        updated.borderWidth = choice;
        if (updated.border == ImageBorder::None) updated.border = ImageBorder::Blue;
        break;
    case CaptureOption::Remember: remember = choice != 0; break;
    }
    if (FitsImageLimits(DecoratedBounds(crop_, updated))) appearance_ = updated;
    else editorStatus_ = L"选区过大，缩小后可增加阴影或边框。";
    if (!preview && option != CaptureOption::Aspect) {
        const auto requested = remember ? std::optional{appearance_} : std::nullopt;
        if (requested != preferences_.captureAppearance) {
            if (saveCaptureAppearance_(requested)) preferences_.captureAppearance = requested;
            else editorStatus_ = L"无法保存截图外观设置。";
        }
    }
    Refresh();
    if (!preview) FocusEditor();
}

/// Duplicate a mark with a small offset when there is room inside the crop.
void CaptureSession::DuplicateAnnotation() {
    const auto selected = SelectedAnnotation();
    if (!selected) return;
    auto copy = *selected;
    const auto bounds = AnnotationBounds(copy);
    auto offset = ConstrainAnnotationOffset(bounds, crop_, {12, 12});
    const auto reverse = ConstrainAnnotationOffset(bounds, crop_, {-12, -12});
    if (!offset.x) offset.x = reverse.x;
    if (!offset.y) offset.y = reverse.y;
    // An irregular selection can clip the offset into transparent space.
    if (!document_->Mask()) MoveAnnotation(copy, offset);
    selected_ = document_->Add(std::move(copy));
    RefreshToolbar();
    Refresh();
}

/// Edit an existing text mark in the native text input dialog.
void CaptureSession::EditAnnotationText() {
    const auto selected = SelectedAnnotation();
    if (!selected || selected->tool != AnnotationTool::Text || selected->points.empty() || !toolbar_) return;
    const auto point = selected->points.front();
    const auto anchor = Offset(ScaleBounds({point.x, point.y, point.x + 1, point.y + 1}, viewScale_), origin_.x, origin_.y);
    const auto expected = sessionId_;
    toolbar_->ShowText({anchor.left, anchor.top}, [this, expected, id = selected->id](std::wstring content) {
        if (!AcceptsResult(expected)) return;
        const auto original = document_->Find(id);
        if (original && !content.empty() && content != original->text) {
            auto updated = *original;
            updated.text = std::move(content);
            document_->Replace(id, std::move(updated));
            Refresh();
        }
        FocusEditor();
    }, selected->text);
}

/// Open the existing text editor for the topmost annotation under the pointer.
bool CaptureSession::EditTextAt(PointPx point) {
    if (!document_ || tool_ || drag_ != Drag::None || toolbar_->TextOpen()) return false;
    CommitNudge();
    const auto mark = HitAnnotation(document_->Freeze(), point);
    if (!mark || mark->tool != AnnotationTool::Text) return false;
    selected_ = mark->id;
    RefreshToolbar();
    Refresh();
    Edit(EditorAction::EditAnnotationText);
    return true;
}

/// Clear the on-image reading selection and its pointer gesture.
void CaptureSession::ClearInlineRecognition() noexcept {
    inlineRecognition_.reset();
    textAnchor_.reset();
    textEnd_.reset();
    hoveredWord_.reset();
    draggingText_ = false;
}

/// Find a word under the pointer, or the closest word while dragging between lines.
std::optional<size_t> CaptureSession::FindRecognizedWord(PointPx point, bool nearest) const {
    if (!inlineRecognition_ || !document_) return {};
    if (!nearest && (!crop_.Contains(point) || (document_->Mask() && !document_->Mask()->Contains(point)))) return {};
    std::optional<size_t> index;
    double best = std::numeric_limits<double>::max();
    const auto& words = inlineRecognition_->locations;
    for (size_t i = 0; i < words.size(); ++i) {
        const auto box = words[i].bounds;
        if (box.Contains(point)) return i;
        const double dx = std::max({0, box.left - point.x, point.x - box.right + 1});
        const double dy = std::max({0, box.top - point.y, point.y - box.bottom + 1});
        const double distance = dx * dx + dy * dy * 4;
        if ((nearest || (dx <= 3 && dy <= 3)) && distance < best) {
            best = distance;
            index = i;
        }
    }
    return index;
}

/// Route reading-mode pointer events without disturbing annotation or crop gestures.
bool CaptureSession::InteractInlineRecognition(const OverlayEvent& event, PointPx point) {
    switch (event.kind) {
    case OverlayEventKind::Press:
    case OverlayEventKind::DoubleClick:
        editorStatus_.clear();
        textAnchor_ = textEnd_ = FindRecognizedWord(point, false);
        draggingText_ = textAnchor_.has_value();
        hoveredWord_ = textAnchor_;
        Refresh();
        return true;
    case OverlayEventKind::Move: {
        const auto word = FindRecognizedWord(point, draggingText_);
        if (word != hoveredWord_) {
            hoveredWord_ = word;
            if (draggingText_ && word) textEnd_ = word;
            Refresh();
        }
        return true;
    }
    case OverlayEventKind::Release:
        if (draggingText_) {
            if (const auto word = FindRecognizedWord(point, true)) textEnd_ = word;
            draggingText_ = false;
            hoveredWord_ = FindRecognizedWord(point, false);
            Refresh();
        }
        return true;
    case OverlayEventKind::LostCapture:
        if (!draggingText_) return true;
        draggingText_ = false;
        hoveredWord_ = FindRecognizedWord(point, false);
        Refresh();
        return true;
    default:
        return false;
    }
}

/// Copy the selected range or the full recognized text when no range is selected.
void CaptureSession::CopyRecognizedText() {
    const auto& words = inlineRecognition_->locations;
    const bool hasRange = textAnchor_ && textEnd_;
    const size_t first = hasRange ? std::min(*textAnchor_, *textEnd_) : 0;
    const size_t end = hasRange ? std::max(*textAnchor_, *textEnd_) + 1 : words.size();
    const bool all = first == 0 && end == words.size();
    const bool useFullText = all && !inlineRecognition_->text.empty();
    std::wstring selected;
    if (!useFullText) {
        for (size_t i = first; i < end; ++i) {
            if (i > first) {
                if (words[i].line != words[i - 1].line) selected += L"\r\n";
                else selected.append(static_cast<size_t>(words[i].spacesBefore), L' ');
            }
            selected += words[i].text;
        }
    }
    const auto& text = useFullText ? inlineRecognition_->text : selected;
    ++clipboardIntent_;
    editorStatus_ = SUCCEEDED(TryWriteClipboardText(owner_, text))
        ? all ? L"已复制全部文字。" : L"已复制选中文字。"
        : L"剪贴板正在使用，请重试。";
    Refresh();
}

void CaptureSession::ShowRecognitionResult(const RecognitionResult& result, uint64_t session) {
    if (!recognitionWindow_) {
        recognitionWindow_ = std::make_unique<RecognitionWindow>(instance_, owner_, setRecognitionCopy_);
    }
    std::function<void()> closed;
    if (session) closed = [this, session] {
        post_([this, session] {
            if (AcceptsResult(session)) FocusEditor();
        });
    };
    recognitionWindow_->Show(result, settings_().copyRecognizedTextDirectly, std::move(closed));
}

void CaptureSession::RecognizeView(const DocumentView& view, RecognitionKind kind, uint64_t session, bool copyText) {
    if (session && recognitionPending_) return;
    copyText = copyText || (kind == RecognitionKind::Text && settings_().copyRecognizedTextDirectly);
    const auto copyTicket = copyText ? ++clipboardIntent_ : 0;
    const bool onImage = session && kind == RecognitionKind::Text && !copyText;
    const auto id = ++recognitionId_;
    recognitionPending_ = session != 0;
    if (recognitionPending_) {
        editorStatus_ = copyText ? L"正在识别并复制 · Esc 可取消" : L"正在识别 · Esc 可取消";
        Refresh();
    }
    if (!graphics_.Post([this, view, kind, session, id, copyTicket, onImage](GraphicsDevice& graphics) {
        Result<CpuImage> pixels = Failure{E_FAIL, L"无法读取识别选区。"};
        try {
            graphics.Ensure();
            pixels = ImageRenderer(graphics).RenderDocument(view, RenderContent::OriginalOnly);
        } catch (...) {}
        post_([this, kind, session, id, copyTicket, onImage, crop = view.crop, pixels = std::move(pixels)]() mutable {
            if (recognitionId_ != id || (session && !AcceptsResult(session))) return;
            if (const auto* failure = std::get_if<Failure>(&pixels)) {
                recognitionPending_ = false;
                editorStatus_ = L"无法读取识别选区，可重试。";
                notice_(failure->message);
                if (session) Refresh();
                return;
            }
            if (!recognition_) recognition_ = std::make_unique<RecognitionService>();
            recognition_->Start({session, id, kind, std::get<CpuImage>(std::move(pixels))},
                [this, id, session, copyTicket, onImage, crop](Result<RecognitionResult> result) {
                    post_([this, id, session, copyTicket, onImage, crop, result = std::move(result)]() mutable {
                        if (recognitionId_ != id || (session && !AcceptsResult(session))) return;
                        recognitionPending_ = false;
                        editorStatus_.clear();
                        if (auto* data = std::get_if<RecognitionResult>(&result)) {
                            if (onImage) {
                                std::erase_if(data->locations, [](const RecognizedWord& word) {
                                    return word.bounds.Empty() || word.text.empty();
                                });
                                if (!document_ || crop_ != crop || drag_ != Drag::None || nudgeStart_) {
                                    editorStatus_ = L"选区正在调整，可重新识别文字。";
                                } else if (data->locations.empty()) {
                                    if (data->text.empty()) editorStatus_ = L"未识别到可复制的文字。";
                                    else ShowRecognitionResult(*data, session);
                                } else {
                                    for (auto& word : data->locations) word.bounds = Offset(word.bounds, crop.left, crop.top);
                                    inlineRecognition_ = std::make_shared<const RecognitionResult>(std::move(*data));
                                    RefreshToolbar();
                                }
                                Refresh();
                                return;
                            }
                            if (copyTicket && copyTicket == clipboardIntent_ && !data->text.empty()) {
                                if (SUCCEEDED(TryWriteClipboardText(owner_, data->text))) {
                                    editorStatus_ = L"已复制识别文字";
                                    if (session) Refresh();
                                    else notice_(editorStatus_);
                                    return;
                                }
                                notice_(L"剪贴板正在使用，可在结果窗口重试复制。");
                            }
                            ShowRecognitionResult(*data, session);
                        } else {
                            editorStatus_ = L"识别未完成，可重试。";
                            notice_(std::get<Failure>(result).message);
                        }
                        if (session) Refresh();
                    });
                });
        });
    })) {
        recognitionPending_ = false;
        editorStatus_ = L"识别任务暂时无法启动，请重试。";
        if (session) Refresh();
        else notice_(editorStatus_);
    }
}

/// Reject any late result from the cancelled recognition request.
void CaptureSession::CancelRecognition() {
    if (!recognitionPending_ && !inlineRecognition_) return;
    ClearInlineRecognition();
    ++recognitionId_;
    recognitionPending_ = false;
    if (recognition_) recognition_->Cancel(sessionId_);
    editorStatus_ = L"已取消识别，可继续编辑。";
    Refresh();
}

void CaptureSession::CopyColor(PointPx point) {
    if (!ImageBounds(source_).Contains(point)) {
        return;
    }
    const auto intent = ++clipboardIntent_;
    const auto id = sessionId_;
    const auto format = colorFormat_;
    graphics_.Post([this, id, intent, point, format, source = source_](GraphicsDevice& graphics) {
        auto result = ImageRenderer(graphics).ReadPixel(source, point);
        post_([this, id, intent, format, result = std::move(result)] {
            if (!AcceptsResult(id) || intent != clipboardIntent_ || state_ != State::Selecting || busy_) return;
            if (const auto* color = std::get_if<Bgra8>(&result); color && color->alpha) {
                wchar_t value[32]{};
                FormatColorValue(value, *color, format);
                const HRESULT status = TryWriteClipboardText(owner_, value);
                editorStatus_ = SUCCEEDED(status) ? L"已复制色值 " + std::wstring(value) : L"剪贴板正在使用，请重试。";
            } else {
                editorStatus_ = L"当前位置没有可复制的色值。";
            }
            Refresh();
        });
    });
}

void CaptureSession::Submit(Output output, DocumentView view, uint64_t id, int rotation) {
    if (busy_ || !FitsImageLimits(view.crop)) {
        return;
    }
    if (id && !view.mask) view.appearance = appearance_;
    const auto decorated = DecoratedBounds(view.crop, view.appearance);
    if (!FitsImageLimits(decorated)) {
        notice_(L"添加阴影后图像尺寸过大，请缩小选区。");
        return;
    }
    std::optional<SaveTarget> destination;
    std::filesystem::path directory;
    if (output == Output::Save) {
        HWND active = GetForegroundWindow();
        DWORD process{};
        GetWindowThreadProcessId(active, &process);
        // The file dialog dispatches window messages while it is open.
        busy_ = true;
        destination = AskSaveTarget(process == GetCurrentProcessId() ? active : owner_);
        if (id && !AcceptsResult(id)) {
            return;
        }
        if (!destination) {
            busy_ = false;
            FocusEditor();
            return;
        }
    }
    if (output == Output::QuickSave) {
        directory = preferences_.saveDirectory;
        if (!directory.is_absolute()) {
            notice_(L"请在设置中选定快速保存目录。");
            return;
        }
    }
    if (output == Output::Copy) ++clipboardIntent_;
    busy_ = true;
    if (id) {
        editorStatus_ = output == Output::Copy ? L"正在准备复制…" : L"正在处理输出…";
        Refresh();
    }
    const auto quickFormat = preferences_.quickSaveFormat == QuickSaveFormat::Jpeg ? ImageFormat::Jpeg : ImageFormat::Png;
    const PointPx position{origin_.x + decorated.left, origin_.y + decorated.top};
    const auto oldPin = editingPin_;
    if (!graphics_.Post([this, id, output, view, position, oldPin, rotation, quickFormat, destination = std::move(destination),
                    directory = std::move(directory)](GraphicsDevice& graphics) mutable {
        const auto fail = [this, id](std::wstring message) {
            post_([this, id, message = std::move(message)] { FinishOutput(id, message, false); });
        };
        try {
            graphics.Ensure();
            ImageRenderer renderer(graphics);
            if (output == Output::Pin || output == Output::NewPin) {
                auto asset = MakePinAsset(renderer, view);
                post_([this, id, output, position, oldPin, asset = std::move(asset)]() mutable {
                    if (id && !AcceptsResult(id)) return;
                    if (const auto* failure = std::get_if<Failure>(&asset)) {
                        FinishOutput(id, failure->message, false);
                        return;
                    }
                    auto& value = std::get<PinAsset>(asset);
                    const auto pin = output == Output::Pin ? oldPin.lock() : nullptr;
                    if (pin) {
                        if (!pinHistory_.RememberEdit(pin)) {
                            FinishOutput(id, L"原贴图超出撤销容量。可从“更多”选择“另存为新贴图”。", false);
                            return;
                        }
                        pin->ReplaceAsset(std::move(value));
                    } else if (!AddPin(std::move(value), position)) {
                        FinishOutput(id, L"无法创建贴图窗口。", false);
                        return;
                    }
                    FinishOutput(id, pin && preferences_.showHints ? L"已应用。可在贴图菜单撤销上次应用。" : L"",
                                 true, output);
                });
                return;
            }
            auto result = renderer.RenderSdr(view);
            if (const auto* failure = std::get_if<Failure>(&result)) {
                fail(failure->message);
                return;
            }
            auto image = std::get<CpuImage>(std::move(result));
            if (rotation) image = RotatePinImage(image, rotation);
            io_->Post([this, id, output, quickFormat, image = std::move(image),
                       destination = std::move(destination), directory = std::move(directory)]() mutable {
                if (output == Output::Copy) {
                    auto payload = BuildClipboardPayload(image);
                    post_([this, id, payload = std::move(payload)]() mutable {
                        if (id && !AcceptsResult(id)) return;
                        if (const auto* failure = std::get_if<Failure>(&payload)) {
                            FinishOutput(id, failure->message, false);
                        } else {
                            BeginCopy(std::get<ClipboardPayload>(std::move(payload)), id);
                        }
                    });
                    return;
                }
                HRESULT saved = E_FAIL;
                std::filesystem::path path;
                if (output == Output::Save && destination) {
                    path = destination->path;
                    saved = SaveImage(image, destination->format, path, destination->overwrite);
                } else {
                    std::error_code error;
                    std::filesystem::create_directories(directory, error);
                    if (!error) {
                        for (unsigned suffix = 0; suffix < 1000; ++suffix) {
                            path = MakeQuickSavePath(directory, quickFormat, suffix);
                            saved = SaveImage(image, quickFormat, path, false);
                            if (saved != HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) &&
                                saved != HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
                                break;
                            }
                        }
                    }
                }
                const auto message = SUCCEEDED(saved) ? L"已保存到 " + path.wstring()
                    : std::wstring(L"无法保存截图，请检查目录权限、可用空间或文件占用。");
                post_([this, id, output, message, saved, path = std::move(path)] {
                    if (id && !AcceptsResult(id)) return;
                    if (SUCCEEDED(saved)) lastSavedImage_ = path;
                    FinishOutput(id, message, SUCCEEDED(saved), output);
                });
            }, [fail] { fail(L"处理截图输出失败，请重试。"); });
        } catch (const winrt::hresult_error&) {
            fail(L"图形设备暂时不可用，请重新截图。");
        } catch (...) {
            fail(L"无法完成图像输出，请重试。");
        }
    })) FinishOutput(id, L"无法启动截图输出，请重试。", false);
}

void CaptureSession::BeginCopy(ClipboardPayload payload, uint64_t id) {
    clipboard_ = std::move(payload);
    clipboardSession_ = id;
    clipboardAttempts_ = 0;
    OnTimer(ClipboardTimer);
}

void CaptureSession::OnTimer(UINT_PTR timer) {
    if (timer == LiveCaptureSession::AutoTimer && live_) {
        live_->OnTimer();
        return;
    }
    if (timer != ClipboardTimer || !clipboard_) {
        return;
    }
    KillTimer(owner_, ClipboardTimer);
    const HRESULT result = TryWriteClipboard(owner_, *clipboard_);
    ++clipboardAttempts_;
    if (result == HRESULT_FROM_WIN32(ERROR_BUSY) && clipboardAttempts_ < 4 &&
        SetTimer(owner_, ClipboardTimer, 30, nullptr)) {
        return;
    }
    const auto id = clipboardSession_;
    clipboard_.reset();
    FinishOutput(id, SUCCEEDED(result) ? L"截图已复制。" : L"剪贴板正在使用，请稍后重试。", SUCCEEDED(result));
}

void CaptureSession::FinishOutput(uint64_t id, std::wstring message, bool success, Output output) {
    if (id && !AcceptsResult(id)) return;
    busy_ = false;
    if (!message.empty()) notice_(message);
    if (!id || !document_) return;
    const bool pin = output == Output::Pin || output == Output::NewPin;
    if (success && rememberRegion_ && !document_->Mask() &&
        std::holds_alternative<std::shared_ptr<const CaptureSnapshot>>(source_)) {
        lastRegion_ = Offset(document_->Freeze().crop, origin_.x, origin_.y);
        lastMonitorLayout_.clear();
        for (const auto& monitor : topology_.monitors) lastMonitorLayout_.emplace_back(monitor.bounds, monitor.dpi);
    }
    if (success && output != Output::Copy) {
        savedRevision_ = document_->Revision();
        savedAppearance_ = appearance_;
    }
    if (success && (pin || copyOnConfirm_ || !preferences_.keepEditingAfterOutput)) {
        Cancel();
        return;
    }
    if (std::exchange(copyOnConfirm_, false)) RefreshToolbar();
    editorStatus_ = success ? output == Output::Copy ? L"已复制，可继续编辑。" : L"已保存，可继续编辑。"
                            : std::move(message);
    Refresh();
    FocusEditor();
}

bool CaptureSession::AddPin(PinAsset asset, PointPx anchor, std::optional<PinViewState> state) {
    const auto pin = std::make_shared<PinWindow>(instance_, graphics_,
        [this](PinWindow& window, PinAction action) { InteractPin(window, action); },
        [this](std::wstring message) { post_([this, message = std::move(message)] { notice_(message); }); }, post_);
    pin->SetBorder(settings_().pinBorder);
    if (FAILED(pin->Show(std::move(asset), anchor))) {
        return false;
    }
    if (state) {
        pin->RotateBy(state->rotation);
        pin->SetZoom(state->zoom);
        pin->SetOpacity(state->opacity);
        if (state->passthrough) pin->SetPassthrough(true);
    }
    pins_.push_back(pin);
    return true;
}

void CaptureSession::SetPinBorder(ImageBorder border) {
    for (const auto& pin : pins_) pin->SetBorder(border);
}

/// Remove the pin and keep its current appearance in the bounded history.
bool CaptureSession::ArchiveAndClosePin(PinWindow& pin) {
    pinHistory_.TakeEdit(pin);
    const bool restorable = pinHistory_.Remember({pin.Asset(), pin.ViewState()});
    pin.Close();
    std::erase_if(pins_, [&](const auto& window) { return window.get() == &pin; });
    return restorable;
}

void CaptureSession::InteractPin(PinWindow& pin, PinAction action) {
    if (action == PinAction::Close) {
        if (!pinHistory_.CanRememberClosed(pin)) {
            const HWND foreground = GetForegroundWindow();
            const HWND parent = GetWindowThreadProcessId(foreground, nullptr) == GetCurrentThreadId() ? foreground : owner_;
            if (MessageBoxW(parent, L"这张贴图超出历史容量，关闭后无法恢复。仍要关闭？",
                            L"关闭贴图", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES) return;
            if (std::ranges::none_of(pins_, [&](const auto& current) { return current.get() == &pin; })) return;
        }
        const bool restorable = ArchiveAndClosePin(pin);
        if (restorable && settings_().showHints) notice_(L"贴图已关闭，可从托盘恢复最近贴图。");
        else if (!restorable) notice_(L"此贴图超出历史容量，已关闭且无法从历史恢复。");
        return;
    }
    if (busy_ || state_ != State::Idle) {
        return;
    }
    if (action == PinAction::UndoApply) {
        if (auto previous = pinHistory_.TakeEdit(pin)) {
            pin.ReplaceAsset(std::move(*previous));
            if (settings_().showHints) notice_(L"已恢复应用前的贴图。");
        }
        return;
    }
    if (action == PinAction::Copy || action == PinAction::Save) {
        Submit(action == PinAction::Copy ? Output::Copy : Output::Save, pin.View(), 0, pin.ViewState().rotation);
        return;
    }
    if (action == PinAction::Recognize || action == PinAction::ScanCode) {
        RecognizeView(pin.View(), action == PinAction::Recognize ? RecognitionKind::Text : RecognitionKind::Qr, 0);
        return;
    }
    if (action != PinAction::Edit) return;
    const auto view = pin.View();
    const auto position = pin.Position();
    const POINT screenPoint{position.x, position.y};
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromPoint(screenPoint, MONITOR_DEFAULTTONEAREST), &monitor)) {
        return;
    }
    const RectPx work{monitor.rcWork.left, monitor.rcWork.top, monitor.rcWork.right, monitor.rcWork.bottom};
    // Fit the editor to the work area without changing the pin's underlying image size.
    const float scale = std::min({1.0f, (std::max(1, work.Width() - 16) / static_cast<float>(view.crop.Width())),
        (std::max(1, work.Height() - 96) / static_cast<float>(view.crop.Height()))});
    const auto size = ScaleBounds(view.crop, scale);
    const PointPx origin{std::clamp(position.x, work.left, std::max(work.left, work.right - size.Width())),
        std::clamp(position.y, work.top, std::max(work.top, work.bottom - size.Height() - 80))};
    preferences_ = settings_();
    topology_ = ReadDesktopTopology();
    editingPin_ = pin.weak_from_this();
    ++sessionId_;
    ShowSource(view.source, origin, view, scale);
}

void CaptureSession::PastePin() {
    if (busy_) {
        return;
    }
    auto input = CopyClipboardPinInput(owner_);
    if (const auto* failure = std::get_if<Failure>(&input)) {
        notice_(failure->message);
        return;
    }
    busy_ = true;
    const auto anchor = CursorPosition();
    auto& pinInput = std::get<ClipboardPinInput>(input);
    if (auto* text = std::get_if<std::wstring>(&pinInput)) {
        graphics_.Post([this, anchor, text = std::move(*text)](GraphicsDevice& graphics) {
            Result<PinAsset> result = Failure{E_FAIL, L"无法生成文字贴图。"};
            try { graphics.Ensure(); ImageRenderer renderer(graphics); result = BuildTextOrColorPin(renderer, text); }
            catch (...) {}
            post_([this, anchor, result = std::move(result)]() mutable {
                busy_ = false;
                if (auto* pin = std::get_if<PinAsset>(&result)) {
                    if (!AddPin(std::move(*pin), anchor)) notice_(L"无法创建贴图窗口。");
                } else notice_(std::get<Failure>(result).message);
            });
        });
        return;
    }
    try {
        io_->Post([this, anchor, input = std::get<ClipboardInput>(std::move(pinInput))] {
        auto decoded = DecodeClipboardImage(input);
        post_([this, anchor, decoded = std::move(decoded)]() mutable {
            busy_ = false;
            if (const auto* error = std::get_if<Failure>(&decoded)) {
                notice_(error->message);
            } else if (!AddPin({std::make_shared<const CpuImage>(std::get<CpuImage>(std::move(decoded))), {}}, anchor)) {
                notice_(L"无法创建贴图窗口。");
            }
        });
        }, [this] {
            post_([this] { FinishOutput(0, L"读取剪贴板图片失败，请重试。", false); });
        });
    } catch (...) {
        FinishOutput(0, L"无法处理剪贴板图片。", false);
    }
}


void CaptureSession::RestorePin() {
    if (const auto* pin = pinHistory_.Newest()) {
        if (AddPin(pin->asset, pin->view.position, pin->view)) pinHistory_.PopNewest();
        else notice_(L"无法恢复贴图。");
    } else notice_(L"本次运行尚无已关闭的贴图。");
}

void CaptureSession::ExitPinPassthrough() {
    for (const auto& pin : pins_) pin->SetPassthrough(false);
}

/// Report whether any pinned window is currently shown on the desktop.
bool CaptureSession::AnyPinVisible() const noexcept {
    return std::ranges::any_of(pins_, [](const auto& pin) { return pin->Visible(); });
}

/// Change the visibility of every pin as a group.
void CaptureSession::TogglePinsVisible() {
    const bool visible = !AnyPinVisible();
    for (const auto& pin : pins_) pin->SetVisible(visible);
}


/// Snapshot the current windows for a tray menu without keeping any pin alive.
std::vector<CaptureSession::PinListing> CaptureSession::CurrentPins() const {
    std::vector<PinListing> list;
    list.reserve(pins_.size());
    for (const auto& pin : pins_) {
        const auto& image = pin->Asset().base;
        if (!image) continue;
        PointPx size{image->width, image->height};
        if (pin->ViewState().rotation % 2) std::swap(size.x, size.y);
        list.push_back({pin, size, pin->Visible()});
    }
    return list;
}

/// Reveal the specific pin selected from a possibly stale tray menu.
void CaptureSession::RevealPin(const std::weak_ptr<PinWindow>& candidate) {
    if (const auto pin = candidate.lock(); pin && std::ranges::find(pins_, pin) != pins_.end()) {
        pin->Reveal();
    }
}

/// Confirm once, then close the pictured set of pins through the normal history path.
void CaptureSession::CloseAllPins() {
    if (pins_.empty()) return;
    const auto batch = pins_;
    const auto message = L"关闭当前 " + std::to_wstring(batch.size()) +
        L" 张贴图？可从托盘恢复历史容量内最近关闭的贴图。";
    if (MessageBoxW(owner_, message.c_str(), L"关闭全部贴图", MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) {
        return;
    }
    size_t closed = 0;
    for (const auto& pin : batch) {
        if (std::ranges::find(pins_, pin) == pins_.end()) continue;
        ArchiveAndClosePin(*pin);
        ++closed;
    }
    if (closed && settings_().showHints) notice_(L"已关闭 " + std::to_wstring(closed) + L" 张贴图。");
}

/// Start recording with the configured audio unless an explicit choice is requested.
void CaptureSession::StartLive(LiveMode mode, bool chooseAudio) {
    if (!document_ || busy_ || state_ != State::Editing) return;
    const auto view = document_->Freeze();
    if (viewScale_ != 1.0f || !editingPin_.expired()) {
        notice_(L"请先在屏幕上框选要捕获的区域。");
        return;
    }
    auto request = MakeLiveRequest(topology_, Offset(view.crop, origin_.x, origin_.y), view.mask.get());
    if (const auto* failure = std::get_if<Failure>(&request)) { notice_(failure->message); return; }
    const bool scrolling = mode == LiveMode::Scroll;
    auto direction = ScrollDirection::Vertical;
    auto audio = preferences_.recordingAudio;
    auto fps = preferences_.recordingFps;
    if (scrolling || chooseAudio) {
        const ContextMenuItem scroll[]{{1, L"纵向长截图"}, {2, L"横向长截图"}};
        ContextMenuItem record[]{
            {1, L"静音录制", {}, true, audio == RecordingAudio::Silent},
            {2, L"录制系统声音", {}, true, audio == RecordingAudio::System},
            {3, L"录制麦克风", {}, true, audio == RecordingAudio::Microphone},
            {4, L"录制系统声音和麦克风", {}, true, audio == RecordingAudio::Both},
            {},
            {0, L"按指定帧率录屏（使用默认音源）"}
        };
        for (const auto rate : RecordingFrameRates) {
            record[5].children.emplace_back(rate, std::to_wstring(rate) + L" FPS", L"", true, rate == fps);
        }
        const auto expected = sessionId_;
        busy_ = true;
        const HWND foreground = GetForegroundWindow();
        const HWND parent = GetWindowThreadProcessId(foreground, nullptr) == GetCurrentThreadId() ? foreground : owner_;
        const auto choices = scrolling ? std::span<const ContextMenuItem>{scroll} : std::span<const ContextMenuItem>{record};
        const auto choice = ShowContextMenu(parent, CursorPosition(), choices);
        if (!AcceptsResult(expected)) return;
        busy_ = false;
        if (!choice) {
            FocusEditor();
            return;
        }
        if (scrolling && choice == 2) direction = ScrollDirection::Horizontal;
        if (!scrolling) {
            if (choice <= 4) audio = static_cast<RecordingAudio>(choice - 1);
            else fps = choice;
        }
    }
    if (!ConfirmDiscard(L"完成采集后会打开新结果，当前未保存的编辑将被释放。取消采集可返回。继续？")) return;
    CancelRecognition();
    auto configuration = std::get<LiveCaptureRequest>(request);
    configuration.includeCursor = !scrolling;
    const bool system = !scrolling && (audio == RecordingAudio::System || audio == RecordingAudio::Both);
    const bool microphone = !scrolling && (audio == RecordingAudio::Microphone || audio == RecordingAudio::Both);
    const RecordingOptions options{RecordingExtent(configuration.region), fps, system, microphone};
    const auto id = ++sessionId_;
    timing_ = {};
    drag_ = Drag::None;
    draft_.reset();
    beforeDrag_.reset();
    toolbar_.reset();
    overlay_.reset();
    state_ = State::Live;
    if (!live_) live_ = std::make_unique<LiveCaptureSession>(instance_, owner_, graphics_, post_);
    const auto result = live_->Start(id, mode, configuration, direction, options,
                                    [this](uint64_t session, LiveOutcome outcome) { CompleteLive(session, std::move(outcome)); });
    if (FAILED(result)) {
        notice_(L"无法打开连续采集控制窗口。");
        RestoreEditor();
    } else if (result == S_FALSE) {
        notice_(scrolling ? L"连续采集已开始。可以从托盘结束采集。" : L"录屏已经就绪。可以从托盘开始录屏。");
    }
}

bool CaptureSession::CanControlLive() const noexcept {
    return live_ && live_->CanControl();
}

void CaptureSession::FinishLive() {
    if (!CanControlLive()) return;
    if (live_->ReadyToRecord()) live_->BeginRecording();
    else live_->Finish();
}

bool CaptureSession::ReadyToRecord() const noexcept {
    return live_ && live_->ReadyToRecord();
}

void CaptureSession::CancelLive() {
    if (CanControlLive()) live_->RequestCancel();
}

void CaptureSession::RestoreEditor() {
    const auto source = source_;
    ShowSource(source, origin_, {}, viewScale_, true);
}

void CaptureSession::CompleteLive(uint64_t id, LiveOutcome outcome) {
    if (state_ != State::Live || !AcceptsResult(id)) return;
    live_->Reset();
    if (const auto* failure = std::get_if<Failure>(&outcome)) {
        notice_(failure->message);
        RestoreEditor();
    } else if (const auto* recording = std::get_if<RecordingArtifact>(&outcome)) {
        Cancel();
        if (!recordingPreview_) recordingPreview_ = std::make_unique<RecordingPreview>(instance_, owner_);
        recordingPreview_->Show(*recording);
    } else if (const auto* scroll = std::get_if<CompletedScroll>(&outcome)) {
        const auto result = *scroll;
        if (!FitsImageLimits(result.crop)) {
            longResults_.push_back(result);
            Cancel();
            notice_(L"超长截图已就绪。可从托盘保存 PNG。");
            return;
        }
        io_->Post([this, id, result] {
            auto pixels = CpuImage::Allocate(result.crop.Width(), result.crop.Height());
            const auto read = result.store->ReadRows(result.crop, 0, pixels.height, pixels.bytes);
            post_([this, id, read, result, pixels = std::move(pixels)]() mutable {
                if (!AcceptsResult(id) || state_ != State::Live) return;
                if (FAILED(read)) {
                    longResults_.push_back(result);
                    notice_(L"无法打开长图编辑。可从托盘重试保存 PNG。");
                    RestoreEditor();
                    return;
                }
                const auto monitor = MonitorFromPoint(POINT{origin_.x, origin_.y}, MONITOR_DEFAULTTONEAREST);
                MONITORINFO info{sizeof(info)};
                GetMonitorInfoW(monitor, &info);
                const RectPx work{info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom};
                const auto scale = std::min({1.f, std::max(1, work.Width() - 24) / static_cast<float>(pixels.width),
                                                  std::max(1, work.Height() - 115) / static_cast<float>(pixels.height)});
                source_ = std::make_shared<const CpuImage>(std::move(pixels));
                const DocumentView view{source_, ImageBounds(source_), {}, {}};
                ++sessionId_;
                ShowSource(source_, {work.left + 12, work.top + 12}, view, scale);
            });
        }, [this, id, result] {
            post_([this, id, result] {
                if (AcceptsResult(id)) {
                    longResults_.push_back(result);
                    notice_(L"无法打开长图编辑。可从托盘重试保存 PNG。");
                    RestoreEditor();
                }
            });
        });
    } else {
        editorStatus_ = L"已取消采集，已返回原截图编辑。";
        RestoreEditor();
    }
}

/// Copy the last successful image export path from the tray menu.
void CaptureSession::CopyLastSavedPath() {
    if (lastSavedImage_.empty() || busy_) return;
    ++clipboardIntent_;
    const auto status = TryWriteClipboardText(owner_, lastSavedImage_.native());
    notice_(SUCCEEDED(status) ? L"已复制截图文件路径。" : L"剪贴板正在使用，请重试。");
}

/// Open the folder that received the last successful image export.
void CaptureSession::OpenLastSavedFolder() const {
    if (lastSavedImage_.empty()) return;
    const auto folder = lastSavedImage_.parent_path();
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
        notice_(L"无法打开截图所在文件夹。");
    }
}

void CaptureSession::SaveLongCapture() {
    if (longResults_.empty() || busy_ || state_ == State::Live) return;
    busy_ = true;
    const auto destination = AskSaveTarget(owner_, true);
    if (!destination) { busy_ = false; return; }
    const auto result = longResults_.front();
    io_->Post([this, result, destination = *destination] {
        const auto saved = SavePngRows(result.crop.Width(), result.crop.Height(),
            [result](uint32_t first, uint32_t count, std::span<std::byte> bytes) {
                return result.store->ReadRows(result.crop, first, count, bytes);
            }, destination.path, destination.overwrite);
        post_([this, result, saved, path = destination.path] {
            busy_ = false;
            if (SUCCEEDED(saved)) {
                if (!longResults_.empty() && longResults_.front().store == result.store) {
                    longResults_.pop_front();
                }
                lastSavedImage_ = path;
                notice_(L"长截图已保存到 " + path.wstring());
            } else notice_(L"长截图保存失败，已保留，可重试。");
        });
    }, [this] {
        post_([this] { busy_ = false; notice_(L"长截图保存失败，已保留。"); });
    });
}

}
