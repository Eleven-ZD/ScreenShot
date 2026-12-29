#include "app/CaptureSession.h"

#include "app/Settings.h"
#include "io/ImageExport.h"
#include "ui/PinContent.h"

#include <shobjidl.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <deque>

namespace screenshot {
namespace {

constexpr UINT_PTR ClipboardTimer = 17;
constexpr unsigned Left = 1;
constexpr unsigned Top = 2;
constexpr unsigned Right = 4;
constexpr unsigned Bottom = 8;

RectPx DragArea(PointPx first, PointPx last, RectPx bounds) {
    auto crop = MakeSelection(first, last);
    ++crop.right;
    ++crop.bottom;
    return Intersect(crop, bounds);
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

unsigned CropEdges(RectPx crop, PointPx point) {
    constexpr int reach = 6;
    const bool horizontal = point.x >= crop.left - reach && point.x <= crop.right + reach;
    const bool vertical = point.y >= crop.top - reach && point.y <= crop.bottom + reach;
    unsigned result{};
    if (vertical) {
        if (std::abs(point.x - crop.left) <= reach) result |= Left;
        else if (std::abs(point.x - crop.right) <= reach) result |= Right;
    }
    if (horizontal) {
        if (std::abs(point.y - crop.top) <= reach) result |= Top;
        else if (std::abs(point.y - crop.bottom) <= reach) result |= Bottom;
    }
    return result;
}

RectPx ResizeCrop(RectPx crop, PointPx delta, RectPx bounds, unsigned edges) {
    if (edges & Left) crop.left = std::clamp(crop.left + delta.x, bounds.left, crop.right - 1);
    if (edges & Right) crop.right = std::clamp(crop.right + delta.x, crop.left + 1, bounds.right);
    if (edges & Top) crop.top = std::clamp(crop.top + delta.y, bounds.top, crop.bottom - 1);
    if (edges & Bottom) crop.bottom = std::clamp(crop.bottom + delta.y, crop.top + 1, bounds.bottom);
    return crop;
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
                               std::function<std::filesystem::path()> saveDirectory)
    : instance_(instance), owner_(owner), measure_(measure), post_(std::move(post)),
      notice_(std::move(notice)), saveDirectory_(std::move(saveDirectory)), io_(std::make_unique<IoWorker>()) {}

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
    if (state_ != State::Idle || busy_) {
        return;
    }
    topology_ = ReadDesktopTopology();
    if (topology_.monitors.empty()) {
        notice_(L"没有可截图的显示器。");
        return;
    }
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
    capture_.TakeSnapshot(id, std::move(request), [this, id, command, origin](Result<CaptureSnapshot> result) {
        post_([this, id, command, origin, result = std::move(result)]() mutable {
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
            if (command != CaptureCommand::Region) {
                initial.emplace(DocumentView{source, ImageBounds(source), {}});
            }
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
        post_([this, id, action] { if (AcceptsResult(id)) Edit(action); });
    });
    state_ = State::Selecting;
    if (resume && document_) {
        crop_ = document_->Freeze().crop;
        state_ = State::Editing;
    } else if (initial) {
        BeginEdit(initial->crop, initial->mask);
        if (document_) {
            for (const auto& shape : initial->annotations) {
                document_->Add(*shape);
            }
        }
    } else if (const auto candidate = FindSnapTarget(topology_.windows, pointer)) {
        crop_ = Intersect(Offset(candidate->bounds, -origin_.x, -origin_.y), ImageBounds(source_));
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
    }
    timing_.firstPresent = timestamp;
    timing_.inputReady = CaptureClock();
    if (measure_ && timing_.hotkey) {
        metrics_.Record(timing_);
    }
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
    editingPin_.reset();
    source_ = {};
    topology_ = {};
    crop_ = {};
    selection_.Reset();
    hitRequest_.reset();
    lastHitMs_ = 0;
    drag_ = Drag::None;
    tool_.reset();
    draft_.reset();
    beforeDrag_.reset();
    selected_.reset();
    busy_ = false;
    timing_ = {};
}

void CaptureSession::OnTopologyChanged() {
    if (state_ != State::Idle) {
        Cancel();
        notice_(L"显示器配置已变化，请重新截图。");
    }
    for (const auto& pin : pins_) {
        pin->Refresh();
    }
}

void CaptureSession::Interact(const OverlayEvent& event) {
    const auto point = ScreenToImage(event.position, origin_, viewScale_);
    switch (event.kind) {
    case OverlayEventKind::Cancel:
        if (!busy_) Cancel();
        break;
    case OverlayEventKind::Key:
        Key(event.key);
        break;
    case OverlayEventKind::Press:
        if (!busy_) Press(point, event.position);
        break;
    case OverlayEventKind::Move:
        if (!busy_) Move(point);
        break;
    case OverlayEventKind::Release:
        if (!busy_) Release(point);
        break;
    case OverlayEventKind::LostCapture:
        if (drag_ != Drag::None) {
            drag_ = Drag::None;
            draft_.reset();
            beforeDrag_.reset();
            if (document_) crop_ = document_->Freeze().crop;
            Refresh();
        }
        break;
    }
}

void CaptureSession::Press(PointPx point, PointPx screen) {
    if (toolbar_->TextOpen()) {
        return;
    }
    anchor_ = cursor_ = point;
    startingCrop_ = crop_;
    if (!document_) {
        if (selection_.Mode() != SelectionMode::Rectangle) {
            selection_.Press(point);
            return;
        }
        drag_ = Drag::NewSelection;
        return;
    }
    if (tool_ && crop_.Contains(point)) {
        Annotation shape;
        shape.tool = *tool_;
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
                if (overlay_) overlay_->Focus();
            });
        } else {
            draft_ = std::move(shape);
            drag_ = Drag::Shape;
        }
        return;
    }

    const auto view = document_->Freeze();
    selected_.reset();
    const auto selected = std::ranges::find_if(view.annotations.rbegin(), view.annotations.rend(),
        [&](const auto& shape) {
            const auto box = AnnotationBounds(*shape);
            return RectPx{box.left - 5, box.top - 5, box.right + 5, box.bottom + 5}.Contains(point);
        });
    edges_ = CropEdges(crop_, point);
    if (edges_) {
        drag_ = Drag::ResizeCrop;
    } else if (crop_.Contains(point) && selected != view.annotations.rend()) {
        selected_ = (*selected)->id;
        beforeDrag_ = **selected;
        draft_ = *beforeDrag_;
        drag_ = Drag::MoveAnnotation;
    } else if (crop_.Contains(point) && !view.mask) {
        drag_ = Drag::MoveCrop;
    }
    Refresh();
}

void CaptureSession::Move(PointPx point) {
    cursor_ = point;
    if (!document_ && selection_.Mode() != SelectionMode::Rectangle) {
        selection_.Move(point);
        Refresh();
        return;
    }
    const PointPx delta{point.x - anchor_.x, point.y - anchor_.y};
    const RectPx bounds = ImageBounds(source_);
    switch (drag_) {
    case Drag::NewSelection:
        crop_ = DragArea(anchor_, point, bounds);
        break;
    case Drag::MoveCrop:
        crop_ = MoveCrop(startingCrop_, delta, bounds);
        break;
    case Drag::ResizeCrop:
        crop_ = ResizeCrop(startingCrop_, delta, bounds, edges_);
        break;
    case Drag::Shape:
        if (draft_ && (draft_->tool == AnnotationTool::Pen || draft_->tool == AnnotationTool::Highlighter)) {
            if (draft_->points.back() != point && draft_->points.size() < 16384) {
                draft_->points.push_back(point);
            }
        } else if (draft_) {
            draft_->points = {anchor_, point};
        }
        break;
    case Drag::MoveAnnotation:
        draft_ = beforeDrag_;
        MoveAnnotation(*draft_, delta);
        break;
    case Drag::None:
        if (!document_) {
            Snap(point);
        }
        break;
    }
    Refresh();
}

void CaptureSession::Snap(PointPx point) {
    const PointPx screen{point.x + origin_.x, point.y + origin_.y};
    const auto window = FindSnapTarget(topology_.windows, screen);
    crop_ = window ? Intersect(Offset(window->bounds, -origin_.x, -origin_.y), ImageBounds(source_)) : RectPx{};
    if (hitRequest_ && hitRequest_->pointer == screen) return;
    hitRequest_.reset();
    const auto now = static_cast<int64_t>(GetTickCount64());
    if (!window || now - lastHitMs_ < 35) return;
    lastHitMs_ = now;
    hitRequest_ = ElementHitRequest{sessionId_, ++hitSequence_, *window, screen};
    if (!elementHit_) elementHit_ = std::make_unique<ElementHitTest>();
    elementHit_->Request(*hitRequest_, [this](ElementHitResult result) {
        post_([this, result = std::move(result)] {
            if (!AcceptsResult(result.request.session) || document_ || drag_ != Drag::None ||
                selection_.Mode() != SelectionMode::Rectangle || !hitRequest_ ||
                !AcceptElementHit(*hitRequest_, result) || !result.bounds) return;
            crop_ = Intersect(Offset(*result.bounds, -origin_.x, -origin_.y), ImageBounds(source_));
            Refresh();
        });
    });
}

void CaptureSession::Release(PointPx point) {
    if (!document_ && selection_.Mode() != SelectionMode::Rectangle) {
        const auto window = FindSnapTarget(topology_.windows, {point.x + origin_.x, point.y + origin_.y});
        selection_.Release(point, window ? Offset(window->bounds, -origin_.x, -origin_.y) : RectPx{});
        Refresh();
        return;
    }
    const auto current = drag_;
    if (current == Drag::None) {
        return;
    }
    const auto candidate = startingCrop_;
    Move(point);
    drag_ = Drag::None;
    if (current == Drag::NewSelection) {
        if (std::abs(point.x - anchor_.x) <= 2 && std::abs(point.y - anchor_.y) <= 2) {
            if (candidate.Contains(point)) crop_ = candidate;
        }
        BeginEdit(crop_);
    } else if ((current == Drag::MoveCrop || current == Drag::ResizeCrop) && document_) {
        document_->SetCrop(crop_);
        RefreshToolbar();
    } else if (draft_ && current == Drag::Shape && crop_.Contains(anchor_)) {
        document_->Add(std::move(*draft_));
    } else if (draft_ && selected_ && current == Drag::MoveAnnotation && anchor_ != point) {
        document_->Replace(*selected_, std::move(*draft_));
    }
    draft_.reset();
    beforeDrag_.reset();
    Refresh();
}

void CaptureSession::BeginEdit(RectPx crop, std::shared_ptr<const SelectionMask> mask) {
    if (!FitsImageLimits(crop)) {
        notice_(L"选区为空或过大，请重新框选。");
        return;
    }
    document_ = std::make_unique<AnnotationDocument>(source_, crop, std::move(mask));
    crop_ = crop;
    state_ = State::Editing;
    if (timing_.inputReady) {
        RefreshToolbar();
    }
}

void CaptureSession::RefreshToolbar() {
    if (toolbar_ && document_) {
        toolbar_->Show(Offset(ScaleBounds(crop_, viewScale_), origin_.x, origin_.y), !editingPin_.expired());
    }
}

void CaptureSession::Refresh() {
    if (!overlay_) {
        return;
    }
    OverlayViewState state{source_, origin_, viewScale_, crop_, cursor_, std::nullopt, std::nullopt, !document_};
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
        if (draft_) {
            if (draft_->id) {
                std::erase_if(state.document->annotations, [&](const auto& item) { return item->id == draft_->id; });
            }
            state.document->annotations.push_back(std::make_shared<const Annotation>(*draft_));
        }
        if (selected_) {
            for (const auto& item : state.document->annotations) {
                if (item->id == *selected_) {
                    state.selectedAnnotation = AnnotationBounds(*item);
                    break;
                }
            }
        }
    }
    overlay_->Present(std::move(state));
}

void CaptureSession::Key(UINT key) {
    if (key == VK_ESCAPE && !busy_) {
        if (drag_ != Drag::None) {
            drag_ = Drag::None;
            draft_.reset();
            beforeDrag_.reset();
            if (document_) crop_ = document_->Freeze().crop;
            Refresh();
        } else {
            Cancel();
        }
        return;
    }
    if (busy_) {
        return;
    }
    const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (!document_) {
        if (key == VK_TAB && drag_ == Drag::None) {
            selection_.Cycle();
            hitRequest_.reset();
            Refresh();
            return;
        }
        if (selection_.Mode() != SelectionMode::Rectangle) {
            if (key == VK_RETURN) {
                if (auto mask = selection_.Mask(ImageBounds(source_))) {
                    const auto bounds = mask->Bounds();
                    BeginEdit(bounds, std::move(mask));
                    Refresh();
                }
            }
            return;
        }
        if (key == 'C') CopyColor(cursor_);
        if (key == VK_RETURN && !crop_.Empty()) {
            BeginEdit(crop_);
            Refresh();
        }
        return;
    }
    if (key == VK_DELETE && selected_) {
        document_->Remove(*selected_);
        selected_.reset();
        Refresh();
    }
    if (key == VK_RETURN || (control && key == 'C')) Edit(EditorAction::Copy);
    if (control && key == 'S') Edit(EditorAction::Save);
    if (control && key == 'Z') Edit(EditorAction::Undo);
    if (control && key == 'Y') Edit(EditorAction::Redo);
}

void CaptureSession::Edit(EditorAction action) {
    if (!document_ || busy_) {
        return;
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
    case EditorAction::Redo:
        if (action == EditorAction::Undo) document_->Undo();
        else document_->Redo();
        selected_.reset();
        crop_ = document_->Freeze().crop;
        RefreshToolbar();
        Refresh();
        break;
    case EditorAction::Copy: Submit(Output::Copy, document_->Freeze(), sessionId_); break;
    case EditorAction::Save: Submit(Output::Save, document_->Freeze(), sessionId_); break;
    case EditorAction::QuickSave: Submit(Output::QuickSave, document_->Freeze(), sessionId_); break;
    case EditorAction::Pin: Submit(Output::Pin, document_->Freeze(), sessionId_); break;
    case EditorAction::Recognize: RecognizeView(document_->Freeze(), RecognitionKind::Text, sessionId_); break;
    case EditorAction::ScanCode: RecognizeView(document_->Freeze(), RecognitionKind::Qr, sessionId_); break;
    case EditorAction::Scroll: StartLive(LiveMode::Scroll); return;
    case EditorAction::Record: StartLive(LiveMode::Record); return;
    case EditorAction::Close:
        Cancel();
        return;
    }
    if (overlay_ && !toolbar_->TextOpen()) {
        overlay_->Focus();
    }
}

void CaptureSession::RecognizeView(const DocumentView& view, RecognitionKind kind, uint64_t session) {
    const auto id = ++recognitionId_;
    graphics_.Post([this, view, kind, session, id](GraphicsDevice& graphics) {
        Result<CpuImage> pixels = Failure{E_FAIL, L"无法读取识别选区。"};
        try {
            graphics.Ensure();
            pixels = ImageRenderer(graphics).RenderDocument(view, RenderContent::OriginalOnly);
        } catch (...) {}
        post_([this, kind, session, id, pixels = std::move(pixels)]() mutable {
            if (recognitionId_ != id || (session && !AcceptsResult(session))) return;
            if (const auto* failure = std::get_if<Failure>(&pixels)) {
                notice_(failure->message);
                return;
            }
            if (!recognition_) recognition_ = std::make_unique<RecognitionService>();
            recognition_->Start({session, id, kind, std::get<CpuImage>(std::move(pixels))},
                [this, id, session](Result<RecognitionResult> result) {
                    post_([this, id, session, result = std::move(result)] {
                        if (recognitionId_ != id || (session && !AcceptsResult(session))) return;
                        if (const auto* data = std::get_if<RecognitionResult>(&result)) {
                            if (!recognitionWindow_) recognitionWindow_ = std::make_unique<RecognitionWindow>(instance_, owner_);
                            recognitionWindow_->Show(*data);
                        } else notice_(std::get<Failure>(result).message);
                    });
                });
        });
    });
}

void CaptureSession::CopyColor(PointPx point) {
    if (!ImageBounds(source_).Contains(point)) {
        return;
    }
    const auto id = sessionId_;
    graphics_.Post([this, id, point, source = source_](GraphicsDevice& graphics) {
        auto result = ImageRenderer(graphics).ReadPixel(source, point);
        post_([this, id, result = std::move(result)] {
            if (!AcceptsResult(id)) return;
            if (const auto* color = std::get_if<Bgra8>(&result); color && color->alpha) {
                wchar_t hex[8]{};
                swprintf_s(hex, L"#%02X%02X%02X", color->red, color->green, color->blue);
                const HRESULT status = TryWriteClipboardText(owner_, hex);
                notice_(SUCCEEDED(status) ? L"已复制色值 " + std::wstring(hex) : L"剪贴板正在使用，请重试。");
            }
        });
    });
}

void CaptureSession::Submit(Output output, const DocumentView& view, uint64_t id, int rotation) {
    if (busy_ || !FitsImageLimits(view.crop)) {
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
            return;
        }
    }
    if (output == Output::QuickSave) {
        directory = saveDirectory_();
        if (!directory.is_absolute()) {
            notice_(L"请在设置中选定快速保存目录。");
            return;
        }
    }
    busy_ = true;
    const PointPx position{origin_.x + view.crop.left, origin_.y + view.crop.top};
    const auto oldPin = editingPin_;
    graphics_.Post([this, id, output, view, position, oldPin, rotation, destination = std::move(destination),
                    directory = std::move(directory)](GraphicsDevice& graphics) mutable {
        const auto fail = [this, id](std::wstring message) {
            post_([this, id, message = std::move(message)] { FinishOutput(id, message, false); });
        };
        try {
            graphics.Ensure();
            ImageRenderer renderer(graphics);
            if (output == Output::Pin) {
                auto asset = MakePinAsset(renderer, view);
                post_([this, id, position, oldPin, asset = std::move(asset)]() mutable {
                    if (id && !AcceptsResult(id)) return;
                    if (const auto* failure = std::get_if<Failure>(&asset)) {
                        FinishOutput(id, failure->message, false);
                        return;
                    }
                    auto& value = std::get<PinAsset>(asset);
                    if (const auto pin = oldPin.lock()) {
                        pin->ReplaceAsset(std::move(value));
                    } else if (!AddPin(std::move(value), position)) {
                        FinishOutput(id, L"无法创建贴图窗口。", false);
                        return;
                    }
                    FinishOutput(id, {}, true);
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
            io_->Post([this, id, output, image = std::move(image),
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
                            path = MakeQuickSavePath(directory, ImageFormat::Png, suffix);
                            saved = SaveImage(image, ImageFormat::Png, path, false);
                            if (saved != HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) &&
                                saved != HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
                                break;
                            }
                        }
                    }
                }
                const auto message = SUCCEEDED(saved) ? L"已保存到 " + path.wstring()
                    : std::wstring(L"无法保存截图，请检查目录权限、可用空间或文件占用。");
                post_([this, id, message, saved] { FinishOutput(id, message, SUCCEEDED(saved)); });
            }, [fail] { fail(L"处理截图输出失败，请重试。"); });
        } catch (const winrt::hresult_error&) {
            fail(L"图形设备暂时不可用，请重新截图。");
        } catch (...) {
            fail(L"无法完成图像输出，请重试。");
        }
    });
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

void CaptureSession::FinishOutput(uint64_t id, std::wstring message, bool success) {
    if (id && !AcceptsResult(id)) {
        return;
    }
    busy_ = false;
    if (!message.empty()) {
        notice_(message);
    }
    if (success && id) {
        Cancel();
    } else if (overlay_) {
        overlay_->Focus();
    }
}

bool CaptureSession::AddPin(PinAsset asset, PointPx anchor, std::optional<PinViewState> state) {
    const auto pin = std::make_shared<PinWindow>(instance_, graphics_,
        [this](PinWindow& window, PinAction action) { InteractPin(window, action); },
        [this](std::wstring message) { post_([this, message = std::move(message)] { notice_(message); }); }, post_);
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

void CaptureSession::InteractPin(PinWindow& pin, PinAction action) {
    if (action == PinAction::Close) {
        pinHistory_.Remember({pin.Asset(), pin.ViewState()});
        pin.Close();
        std::erase_if(pins_, [&](const auto& window) { return window.get() == &pin; });
        return;
    }
    if (busy_ || state_ != State::Idle) {
        return;
    }
    if (action == PinAction::Copy) {
        Submit(Output::Copy, pin.View(), 0, pin.ViewState().rotation);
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


void CaptureSession::StartLive(LiveMode mode) {
    if (!document_ || busy_ || state_ != State::Editing) return;
    const auto view = document_->Freeze();
    if (viewScale_ != 1.0f || !editingPin_.expired()) {
        notice_(L"请先在屏幕上框选要捕获的区域。");
        return;
    }
    auto request = MakeLiveRequest(topology_, Offset(view.crop, origin_.x, origin_.y), view.mask.get());
    if (const auto* failure = std::get_if<Failure>(&request)) { notice_(failure->message); return; }
    const auto menu = CreatePopupMenu();
    if (!menu) return;
    if (mode == LiveMode::Scroll) {
        AppendMenuW(menu, MF_STRING, 1, L"纵向长截图");
        AppendMenuW(menu, MF_STRING, 2, L"横向长截图");
    } else {
        AppendMenuW(menu, MF_STRING, 1, L"静音录制");
        AppendMenuW(menu, MF_STRING, 2, L"录制系统声音");
        AppendMenuW(menu, MF_STRING, 3, L"录制麦克风");
        AppendMenuW(menu, MF_STRING, 4, L"录制系统声音和麦克风");
    }
    const auto point = CursorPosition();
    const auto expected = sessionId_;
    busy_ = true;
    HWND parent = GetForegroundWindow();
    DWORD pid{};
    GetWindowThreadProcessId(parent, &pid);
    if (pid != GetCurrentProcessId()) parent = owner_;
    const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, parent, nullptr);
    DestroyMenu(menu);
    if (!AcceptsResult(expected)) return;
    busy_ = false;
    if (!choice) return;
    if (recognition_) recognition_->Cancel(sessionId_);
    auto configuration = std::get<LiveCaptureRequest>(request);
    configuration.includeCursor = mode == LiveMode::Record;
    const auto direction = choice == 2 ? ScrollDirection::Horizontal : ScrollDirection::Vertical;
    const RecordingOptions options{RecordingExtent(configuration.region), 30, choice == 2 || choice == 4,
                                                                            choice == 3 || choice == 4};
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
        notice_(L"连续采集已开始。可以从托盘结束采集。");
    }
}

void CaptureSession::FinishLive() {
    if (live_ && live_->Active()) live_->Finish();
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
            longResult_ = result;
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
                    longResult_ = result;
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
                if (AcceptsResult(id)) { longResult_ = result; RestoreEditor(); }
            });
        });
    } else RestoreEditor();
}

void CaptureSession::SaveLongCapture() {
    if (!longResult_ || busy_ || state_ == State::Live) return;
    busy_ = true;
    const auto destination = AskSaveTarget(owner_, true);
    if (!destination) { busy_ = false; return; }
    const auto result = *longResult_;
    io_->Post([this, result, destination = *destination] {
        const auto saved = SavePngRows(result.crop.Width(), result.crop.Height(),
            [result](uint32_t first, uint32_t count, std::span<std::byte> bytes) {
                return result.store->ReadRows(result.crop, first, count, bytes);
            }, destination.path, destination.overwrite);
        post_([this, result, saved, path = destination.path] {
            busy_ = false;
            if (SUCCEEDED(saved)) {
                if (longResult_ && longResult_->store == result.store) longResult_.reset();
                notice_(L"长截图已保存到 " + path.wstring());
            } else notice_(L"长截图保存失败，已保留，可重试。");
        });
    }, [this] {
        post_([this] { busy_ = false; notice_(L"长截图保存失败，已保留。"); });
    });
}

}
