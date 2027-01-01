#include "ui/LiveCaptureControls.h"
#include "app/Settings.h"
#include "ui/CaptureUiLayout.h"
#include "ui/CaptureUiStyle.h"
#include "ui/ContextMenu.h"
#include "ui/ToolbarIcons.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <utility>

namespace screenshot {
namespace {
constexpr wchar_t ClassName[] = L"ScreenshotTool.LiveControl";
constexpr wchar_t FrameClass[] = L"ScreenshotTool.RecordingFrame";
constexpr wchar_t PreviewClass[] = L"ScreenshotTool.ScrollPreview";
constexpr UINT CompleteId = 1, CancelId = 2, StartTrim = 4, EndTrim = 5;
constexpr UINT StartLabel = 9, EndLabel = 10;
constexpr UINT PauseId = 11, MuteId = 12, MoveId = 13;
constexpr UINT BackId = 14, ForwardId = 15, TrimId = 16, FpsId = 17;
constexpr UINT_PTR ClockTimer = 1;
constexpr PointPx RecordSize{380, 46};
constexpr PointPx ScrollSize{372, 46};
constexpr int TrimHeight = 37;
constexpr unsigned RecordRed = 0xFF777B;

struct RecordButton {
    UINT id;
    const wchar_t* label;
    ToolbarGlyph glyph;
};

constexpr RecordButton RecordButtons[]{
    {CompleteId, L"开始录屏", ToolbarGlyph::StartRecording},
    {PauseId, L"暂停录制", ToolbarGlyph::PauseRecording},
    {MuteId, L"静音", ToolbarGlyph::Volume},
    {MoveId, L"按住拖动录屏区域", ToolbarGlyph::Move},
    {CancelId, L"取消录制", ToolbarGlyph::Close}
};

constexpr RecordButton ScrollButtons[]{
    {BackId, L"反向自动滚动", ToolbarGlyph::ArrowLeft},
    {ForwardId, L"正向自动滚动", ToolbarGlyph::ArrowRight},
    {TrimId, L"裁剪长截图的首尾", ToolbarGlyph::Scissors},
    {MoveId, L"拖动工具栏", ToolbarGlyph::Move},
    {CancelId, L"取消长截图", ToolbarGlyph::Close},
    {CompleteId, L"完成长截图", ToolbarGlyph::Check}
};

std::span<const RecordButton> ButtonsFor(LiveMode mode) noexcept {
    if (mode == LiveMode::Scroll) return ScrollButtons;
    return RecordButtons;
}

const wchar_t* AutoHint(ScrollDirection axis, bool forward) noexcept {
    if (axis == ScrollDirection::Vertical) return forward ? L"向下自动滚动" : L"向上自动滚动";
    return forward ? L"向右自动滚动" : L"向左自动滚动";
}

COLORREF Rgb(unsigned color) noexcept {
    return RGB((color >> 16) & 255, (color >> 8) & 255, color & 255);
}

RECT NativeRect(RectPx rect) noexcept {
    return {rect.left, rect.top, rect.right, rect.bottom};
}

RectPx ScreenRect(const RECT& rect) noexcept {
    return {rect.left, rect.top, rect.right, rect.bottom};
}

void Fill(HDC dc, RECT rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

RectPx ToolbarPlacement(RectPx work, RectPx region, PointPx size, unsigned dpi, bool excluded) noexcept {
    const auto placed = PlaceToolbar(work, region, size, dpi);
    if (placed.Empty() || excluded || Intersect(placed, region).Empty()) return placed;
    const RectPx alternatives[]{
        {work.left, work.top, std::min(work.right, region.left), work.bottom},
        {std::max(work.left, region.right), work.top, work.right, work.bottom},
        {work.left, work.top, work.right, std::min(work.bottom, region.top)},
        {work.left, std::max(work.top, region.bottom), work.right, work.bottom}
    };
    for (const auto area : alternatives) {
        if (area.Width() < size.x || area.Height() < size.y) continue;
        const int x = std::clamp(placed.left, area.left, area.right - size.x);
        const int y = std::clamp(placed.top, area.top, area.bottom - size.y);
        return {x, y, x + size.x, y + size.y};
    }
    return {};
}
}

LiveCaptureControls::~LiveCaptureControls() { Close(); }

HRESULT LiveCaptureControls::Show(LiveMode mode, const LiveCaptureRequest& request,
                                  ScrollDirection direction, RecordingOptions recording, Action action, RegionChanged regionChanged) {
    Close();
    ending_ = false;
    mode_ = mode;
    const bool record = mode == LiveMode::Record;
    scrollDirection_ = direction;
    recordAudio_ = record && (recording.loopback || recording.microphone);
    fps_ = recording.fps;
    action_ = std::move(action);
    regionChanged_ = std::move(regionChanged);
    captureRegion_ = request.region;
    monitorBounds_ = request.monitor.bounds;

    WNDCLASSW cls{};
    cls.lpfnWndProc = Proc;
    cls.hInstance = instance_;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = ClassName;
    RegisterClassW(&cls);

    constexpr DWORD flags = WS_POPUP | WS_CLIPCHILDREN;
    const DWORD exFlags = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (record ? WS_EX_NOACTIVATE : 0);
    const auto px = [&](int dip) { return capture_ui::ToPixels(dip, request.monitor.dpi); };
    auto work = request.monitor.bounds;
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(request.monitor.handle, &info)) {
        work = ScreenRect(info.rcWork);
    }
    if (work.Empty()) return E_INVALIDARG;
    workArea_ = work;
    const auto size = record ? RecordSize : ScrollSize;
    const int width = std::min(work.Width(), px(size.x));
    const int height = std::min(work.Height(), px(size.y));
    const auto region = request.region;
    const auto placed = PlaceToolbar(work, region, {width, height}, request.monitor.dpi);
    const PointPx anchor{placed.left, placed.top};
    window_ = CreateWindowExW(exFlags, ClassName, record ? L"屏幕录制" : L"长截图",
                              flags, anchor.x, anchor.y, width, height, owner_, nullptr, instance_, this);
    if (!window_) return LastErrorResult();

    excluded_ = SetWindowDisplayAffinity(window_, WDA_EXCLUDEFROMCAPTURE) != FALSE;
    ShowCaptureFrame();
    const auto toolbar = ToolbarPlacement(work, region, {width, height}, request.monitor.dpi, excluded_ || record);
    if (!toolbar.Empty()) {
        SetWindowPos(window_, HWND_TOPMOST, toolbar.left, toolbar.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    if (!record) ShowScrollPreview(work);
    return toolbar.Empty() ? S_FALSE : S_OK;
}

/// Outline the capture area without intercepting clicks or appearing in the captured pixels.
void LiveCaptureControls::ShowCaptureFrame() {
    const auto region = captureRegion_;
    WNDCLASSW cls{};
    cls.lpfnWndProc = FrameProc;
    cls.hInstance = instance_;
    cls.lpszClassName = FrameClass;
    RegisterClassW(&cls);

    const DWORD ex = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
        (CanResizeRegion() ? 0 : WS_EX_TRANSPARENT);
    frame_ = CreateWindowExW(ex,
        FrameClass, nullptr, WS_POPUP, region.left, region.top, region.Width(), region.Height(),
        owner_, nullptr, instance_, this);
    if (!frame_) return;
    frameExcluded_ = SetWindowDisplayAffinity(frame_, WDA_EXCLUDEFROMCAPTURE) != FALSE;
    if (!SetLayeredWindowAttributes(frame_, 0, 255, LWA_ALPHA)) {
        DestroyWindow(std::exchange(frame_, nullptr));
        return;
    }
    PositionCaptureFrame();
}

void LiveCaptureControls::PositionCaptureFrame() {
    if (!frame_) return;
    const auto region = captureRegion_;
    const int stroke = style_.Px(mode_ == LiveMode::Record ? 3 : 2);
    const bool handles = CanResizeRegion();
    const bool inside = frameExcluded_ || handles;
    const RectPx outer = inside ? region : Intersect(monitorBounds_, {region.left - stroke, region.top - stroke,
                                                                     region.right + stroke, region.bottom + stroke});
    const RectPx inner = inside ? RectPx{region.left + stroke, region.top + stroke, region.right - stroke,
                                        region.bottom - stroke} : region;
    const auto ring = CreateRectRgn(0, 0, outer.Width(), outer.Height());
    const auto cutout = inner.Empty() ? CreateRectRgn(0, 0, 0, 0) :
        CreateRectRgn(inner.left - outer.left, inner.top - outer.top, inner.right - outer.left, inner.bottom - outer.top);
    auto shape = ring && cutout ? CombineRgn(ring, ring, cutout, RGN_DIFF) : ERROR;
    if (cutout) DeleteObject(cutout);
    if (handles && shape > NULLREGION) {
        const int side = std::min({style_.Px(10), outer.Width(), outer.Height()});
        const int xs[]{0, outer.Width() - side};
        const int ys[]{0, outer.Height() - side};
        for (const int y : ys) for (const int x : xs) {
            if (const auto grip = CreateRectRgn(x, y, x + side, y + side)) {
                shape = CombineRgn(ring, ring, grip, RGN_OR);
                DeleteObject(grip);
            }
        }
    }
    if (shape <= NULLREGION || !SetWindowRgn(frame_, ring, FALSE)) {
        if (ring) DeleteObject(ring);
        ShowWindow(frame_, SW_HIDE);
        return;
    }
    const auto style = GetWindowLongPtrW(frame_, GWL_EXSTYLE);
    const auto updated = handles ? style & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT) : style | WS_EX_TRANSPARENT;
    if (updated != style) SetWindowLongPtrW(frame_, GWL_EXSTYLE, updated);
    SetWindowPos(frame_, HWND_TOPMOST, outer.left, outer.top, outer.Width(), outer.Height(),
                 SWP_NOACTIVATE | SWP_SHOWWINDOW | (updated != style ? SWP_FRAMECHANGED : 0));
    InvalidateRect(frame_, nullptr, FALSE);
}

bool LiveCaptureControls::CanResizeRegion() const noexcept {
    return mode_ == LiveMode::Record && !recording_ && !ending_;
}

void LiveCaptureControls::ApplyRecordingRegion(RectPx region) {
    if (region == captureRegion_ || !regionChanged_) return;
    RECT client{};
    GetClientRect(window_, &client);
    const auto toolbar = ToolbarPlacement(workArea_, region, {client.right, client.bottom}, GetDpiForWindow(window_),
                                          excluded_ || CanResizeRegion());
    if (toolbar.Empty() || !regionChanged_(region)) return;
    captureRegion_ = region;
    PositionCaptureFrame();
    SetWindowPos(window_, HWND_TOPMOST, toolbar.left, toolbar.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    InvalidateReadout();
}

void LiveCaptureControls::StartRegionDrag(HWND control, PointPx pointer, unsigned edges) {
    if (ending_) return;
    dragPointer_ = pointer;
    dragRegion_ = captureRegion_;
    resizeEdges_ = edges;
    const auto foreground = GetForegroundWindow();
    if (foreground != window_ && SetForegroundWindow(window_)) previousForeground_ = foreground;
    SetCapture(control);
    if (GetCapture() != control) EndRegionDrag();
}

void LiveCaptureControls::DragRecordingRegion(PointPx pointer) {
    if (!dragPointer_ || ending_) return;
    const PointPx delta{pointer.x - dragPointer_->x, pointer.y - dragPointer_->y};
    if (!resizeEdges_) {
        ApplyRecordingRegion(NudgeCrop(dragRegion_, delta, monitorBounds_, false));
        return;
    }
    if (!CanResizeRegion()) return;
    auto region = dragRegion_;
    const int minWidth = std::min(2, region.Width());
    const int minHeight = std::min(2, region.Height());
    if (resizeEdges_ & ResizeLeft) region.left = std::clamp(region.left + delta.x, monitorBounds_.left, region.right - minWidth);
    if (resizeEdges_ & ResizeTop) region.top = std::clamp(region.top + delta.y, monitorBounds_.top, region.bottom - minHeight);
    if (resizeEdges_ & ResizeRight) region.right = std::clamp(region.right + delta.x, region.left + minWidth, monitorBounds_.right);
    if (resizeEdges_ & ResizeBottom) region.bottom = std::clamp(region.bottom + delta.y, region.top + minHeight, monitorBounds_.bottom);
    if (FitsImageLimits(region)) ApplyRecordingRegion(region);
}

void LiveCaptureControls::EndRegionDrag() noexcept {
    dragPointer_.reset();
    resizeEdges_ = 0;
    const auto foreground = std::exchange(previousForeground_, nullptr);
    if (foreground && GetForegroundWindow() == window_ && IsWindow(foreground)) SetForegroundWindow(foreground);
}

LRESULT CALLBACK LiveCaptureControls::FrameProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<LiveCaptureControls*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    const bool handles = self && self->CanResizeRegion();
    if (message == WM_NCHITTEST) return handles ? HTCLIENT : HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ERASEBKGND) return TRUE;
    if (handles && message == WM_SETCURSOR) {
        POINT point{};
        GetCursorPos(&point);
        const auto edges = HitResizeEdges(self->captureRegion_, {point.x, point.y}, GetDpiForWindow(window), 1.0f);
        const bool horizontal = (edges & (ResizeLeft | ResizeRight)) != 0;
        const bool vertical = (edges & (ResizeTop | ResizeBottom)) != 0;
        const auto cursor = horizontal && vertical ? ((edges == (ResizeLeft | ResizeTop) || edges == (ResizeRight | ResizeBottom))
            ? IDC_SIZENWSE : IDC_SIZENESW) : horizontal ? IDC_SIZEWE : vertical ? IDC_SIZENS : IDC_ARROW;
        SetCursor(LoadCursorW(nullptr, cursor));
        return TRUE;
    }
    if (handles && (message == WM_LBUTTONDOWN || message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(window, &point);
        if (message == WM_LBUTTONDOWN) {
            if (const auto edges = HitResizeEdges(self->captureRegion_, {point.x, point.y}, GetDpiForWindow(window), 1.0f)) {
                self->StartRegionDrag(window, {point.x, point.y}, edges);
            }
        } else if (self->dragPointer_ && GetCapture() == window) {
            self->DragRecordingRegion({point.x, point.y});
            if (message == WM_LBUTTONUP) ReleaseCapture();
        }
        return 0;
    }
    if (self && message == WM_CAPTURECHANGED) self->EndRegionDrag();
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        Fill(dc, paint.rcPaint, Rgb(self && self->mode_ == LiveMode::Record ? capture_ui::Accent : RecordRed));
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

void LiveCaptureControls::CreateToolbarButtons() {
    tooltip_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        window_, nullptr, instance_, nullptr);
    if (tooltip_ && !SetWindowDisplayAffinity(tooltip_, WDA_EXCLUDEFROMCAPTURE)) {
        DestroyWindow(std::exchange(tooltip_, nullptr));
    }
    for (const auto& spec : ButtonsFor(mode_)) {
        const auto button = style_.Button(spec.label, spec.id);
        if (!button) continue;
        const auto hint = spec.id == MuteId && !recordAudio_ ? L"本次录制未启用音频"
            : spec.id == BackId || spec.id == ForwardId ? AutoHint(scrollDirection_, spec.id == ForwardId) : spec.label;
        SetWindowTextW(button, hint);
        if (tooltip_) {
            TOOLINFOW tool{sizeof(tool)};
            tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            tool.hwnd = window_;
            tool.uId = reinterpret_cast<UINT_PTR>(button);
            tool.lpszText = const_cast<wchar_t*>(hint);
            SendMessageW(tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        if (spec.id == PauseId || spec.id == MuteId) EnableWindow(button, FALSE);
        if (spec.id == MoveId) SetWindowSubclass(button, MoveButtonProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }
    if (mode_ == LiveMode::Record) {
        style_.Button((std::to_wstring(fps_) + L" FPS").c_str(), FpsId);
    } else {
        style_.Control(L"STATIC", L"裁开头", SS_LEFT, StartLabel);
        InstallEditContextMenu(style_.Control(L"EDIT", L"0", WS_TABSTOP | ES_NUMBER, StartTrim));
        style_.Control(L"STATIC", L"裁末尾", SS_LEFT, EndLabel);
        InstallEditContextMenu(style_.Control(L"EDIT", L"0", WS_TABSTOP | ES_NUMBER, EndTrim));
        for (const UINT id : {StartLabel, StartTrim, EndLabel, EndTrim}) ShowWindow(GetDlgItem(window_, id), SW_HIDE);
    }
}

void LiveCaptureControls::SetButtonHint(UINT id, const wchar_t* label) noexcept {
    const auto button = GetDlgItem(window_, id);
    if (!button) return;
    SetWindowTextW(button, label);
    InvalidateRect(button, nullptr, FALSE);
    if (!tooltip_) return;
    TOOLINFOW tool{sizeof(tool)};
    tool.uFlags = TTF_IDISHWND;
    tool.hwnd = window_;
    tool.uId = reinterpret_cast<UINT_PTR>(button);
    tool.lpszText = const_cast<wchar_t*>(label);
    SendMessageW(tooltip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
}

LRESULT CALLBACK LiveCaptureControls::MoveButtonProc(HWND button, UINT message, WPARAM wParam, LPARAM lParam,
                                                       UINT_PTR id, DWORD_PTR data) {
    auto& self = *reinterpret_cast<LiveCaptureControls*>(data);
    if (message == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        return TRUE;
    }
    if (message == WM_LBUTTONDOWN) {
        POINT pointer{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(button, &pointer);
        if (self.mode_ == LiveMode::Scroll) {
            return SendMessageW(GetParent(button), WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(pointer.x, pointer.y));
        }
        self.StartRegionDrag(button, {pointer.x, pointer.y}, 0);
        return 0;
    }
    if (self.dragPointer_ && GetCapture() == button && (message == WM_MOUSEMOVE || message == WM_LBUTTONUP)) {
        POINT pointer{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ClientToScreen(button, &pointer);
        self.DragRecordingRegion({pointer.x, pointer.y});
        if (message == WM_LBUTTONUP) ReleaseCapture();
        return 0;
    }
    if (message == WM_CAPTURECHANGED) self.EndRegionDrag();
    if (message == WM_NCDESTROY) RemoveWindowSubclass(button, MoveButtonProc, id);
    return DefSubclassProc(button, message, wParam, lParam);
}

void LiveCaptureControls::RefreshFonts() {
    const auto text = CreateFontW(-style_.Px(16), 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, capture_ui::CaptureFont);
    if (const auto previous = std::exchange(recordFont_, text)) DeleteObject(previous);
    if (const auto previous = std::exchange(iconFont_, CreateToolbarIconFont(style_.Px(ToolbarIconDip)))) DeleteObject(previous);
}

void LiveCaptureControls::LayoutToolbar() {
    RECT client{};
    if (!GetClientRect(window_, &client) || client.right <= 0 || client.bottom <= 0) return;
    const auto px = [&](int dip) { return style_.Px(dip); };
    const int padding = std::min<int>(px(5), std::min(client.right, client.bottom) / 4);
    const int barHeight = std::min<int>(client.bottom, px(RecordSize.y));
    const auto buttons = ButtonsFor(mode_);
    const int count = static_cast<int>(buttons.size());
    const int available = client.right - 2 * padding;
    const int buttonWidth = std::min(px(35), available / (count + 2));
    const int gap = std::min(px(9), (available - count * buttonWidth) / 4);
    int x = client.right - padding - count * buttonWidth - gap;
    const int readoutLeft = std::min(x, padding + px(10));
    if (const auto fpsButton = GetDlgItem(window_, FpsId)) {
        const int fpsWidth = std::min(px(85), std::max(0, x - readoutLeft) * 3 / 5);
        MoveWindow(fpsButton, x - fpsWidth, padding, fpsWidth, barHeight - 2 * padding, TRUE);
        toolbarReadout_ = {readoutLeft, padding, x - fpsWidth, barHeight - padding};
    } else toolbarReadout_ = {readoutLeft, padding, x - padding, barHeight - padding};
    for (const auto& spec : buttons) {
        if (spec.id == MoveId) {
            toolbarDivider_ = x + gap / 2;
            x += gap;
        }
        if (const auto button = GetDlgItem(window_, spec.id)) {
            MoveWindow(button, x, padding, buttonWidth, std::max(1, barHeight - 2 * padding), TRUE);
        }
        x += buttonWidth;
    }
    if (mode_ == LiveMode::Scroll && trimVisible_) {
        const int half = client.right / 2;
        const int labelWidth = std::min(px(52), half / 2);
        const int y = barHeight + px(3);
        const auto place = [&](UINT label, UINT edit, int left) {
            MoveWindow(GetDlgItem(window_, label), left + padding, y + px(4), labelWidth, px(22), TRUE);
            MoveWindow(GetDlgItem(window_, edit), left + padding + labelWidth, y,
                       std::max(1, half - labelWidth - 2 * padding), px(25), TRUE);
        };
        place(StartLabel, StartTrim, 0);
        place(EndLabel, EndTrim, half);
    }
    const auto shape = CreateRoundRectRgn(0, 0, client.right, client.bottom, px(14), px(14));
    if (shape && !SetWindowRgn(window_, shape, FALSE)) DeleteObject(shape);
}

void LiveCaptureControls::ToggleTrim() {
    RECT bounds{};
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetWindowRect(window_, &bounds) || !GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const int height = style_.Px(ScrollSize.y + (trimVisible_ ? 0 : TrimHeight));
    const auto work = ScreenRect(monitor.rcWork);
    const auto placed = PlaceToolbar(work, captureRegion_, {bounds.right - bounds.left, height}, GetDpiForWindow(window_));
    if (placed.Empty() || (!excluded_ && !Intersect(placed, captureRegion_).Empty())) return;
    trimVisible_ = !trimVisible_;
    for (const UINT id : {StartLabel, StartTrim, EndLabel, EndTrim}) {
        ShowWindow(GetDlgItem(window_, id), trimVisible_ ? SW_SHOWNA : SW_HIDE);
    }
    SetWindowPos(window_, nullptr, placed.left, placed.top, placed.Width(), placed.Height(), SWP_NOACTIVATE | SWP_NOZORDER);
    InvalidateRect(GetDlgItem(window_, TrimId), nullptr, FALSE);
    if (trimVisible_) SetFocus(GetDlgItem(window_, StartTrim));
}

void LiveCaptureControls::ChooseFrameRate() {
    if (!CanResizeRegion()) return;
    const HWND toolbar = window_;
    RECT button{};
    if (!GetWindowRect(GetDlgItem(toolbar, FpsId), &button)) return;
    std::vector<ContextMenuItem> items;
    for (const auto rate : RecordingFrameRates) {
        items.emplace_back(rate, std::to_wstring(rate) + L" FPS", L"", true, rate == fps_);
    }
    const auto foreground = GetForegroundWindow();
    SetForegroundWindow(toolbar);
    const auto choice = ShowContextMenu(toolbar, {button.left, button.top}, items,
        {TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL, ScreenRect(button), true});
    if (foreground && foreground != toolbar && GetForegroundWindow() == toolbar && IsWindow(foreground)) {
        SetForegroundWindow(foreground);
    }
    if (!choice || window_ != toolbar || !CanResizeRegion()) return;
    fps_ = choice;
    SetDlgItemTextW(toolbar, FpsId, (std::to_wstring(fps_) + L" FPS").c_str());
    InvalidateRect(GetDlgItem(toolbar, FpsId), nullptr, FALSE);
    action_(LiveControl::SetFrameRate, static_cast<int>(choice), 0);
}

void LiveCaptureControls::PaintToolbar() {
    using namespace capture_ui;
    PAINTSTRUCT paint{};
    const auto dc = BeginPaint(window_, &paint);
    RECT client{};
    GetClientRect(window_, &client);
    const bool highContrast = style_.HighContrast();
    const auto background = highContrast ? GetSysColor(COLOR_WINDOW) : Rgb(Shade);
    const auto border = highContrast ? GetSysColor(COLOR_WINDOWTEXT) : Rgb(mode_ == LiveMode::Record ? AccentPressed : Border);
    Fill(dc, client, border);
    const int saved = SaveDC(dc);
    if (saved) {
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCBrushColor(dc, background);
        SetDCPenColor(dc, border);
        const auto radius = style_.Px(14);
        RoundRect(dc, client.left, client.top, client.right, client.bottom, radius, radius);
        const int inset = style_.Px(11);
        const int barHeight = std::min<int>(client.bottom, style_.Px(RecordSize.y));
        if (mode_ == LiveMode::Record && !highContrast) {
            const int width = style_.Px(6);
            Fill(dc, {0, 0, width, barHeight}, Rgb(Accent));
        }
        Fill(dc, {toolbarDivider_, inset, toolbarDivider_ + 1, barHeight - inset}, highContrast ? border : Rgb(Border));
        if (trimVisible_) Fill(dc, {inset, barHeight - 1, client.right - inset, barHeight}, border);

        wchar_t readout[64]{};
        const wchar_t* label = ending_ ? endingStatus_ : L"正在准备录制…";
        if (mode_ == LiveMode::Scroll && !ending_) {
            if (!scrollStatus_.empty()) label = scrollStatus_.c_str();
            else {
                const auto size = scrollBounds_.Empty() ? captureRegion_ : scrollBounds_;
                swprintf_s(readout, L"%d × %d", size.Width(), size.Height());
                label = readout;
            }
        } else if (!ending_ && !recording_) {
            swprintf_s(readout, L"%d × %d", captureRegion_.Width(), captureRegion_.Height());
            label = readout;
        } else if (!ending_ && firstFrame_) {
            const auto now = pausedAt_ ? pausedAt_ : GetTickCount64();
            const auto seconds = firstFrame_ ? (now - firstFrame_ - pausedTime_) / 1000 : 0;
            if (seconds < 3600) swprintf_s(readout, L"%02llu:%02llu", seconds / 60, seconds % 60);
            else swprintf_s(readout, L"%llu:%02llu:%02llu", seconds / 3600, seconds / 60 % 60, seconds % 60);
            label = readout;
        }
        auto bounds = NativeRect(toolbarReadout_);
        SelectObject(dc, recordFont_ ? recordFont_ : GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, highContrast ? GetSysColor(COLOR_WINDOWTEXT) : Rgb(Text));
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, label, -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        RestoreDC(dc, saved);
    }
    EndPaint(window_, &paint);
}

void LiveCaptureControls::DrawToolbarButton(const DRAWITEMSTRUCT& item) const {
    using namespace capture_ui;
    const auto buttons = ButtonsFor(mode_);
    const auto spec = std::ranges::find(buttons, item.CtlID, &RecordButton::id);
    const bool frameRate = item.CtlID == FpsId;
    if (spec == buttons.end() && !frameRate) return;
    const auto dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    const auto rect = item.rcItem;
    const bool enabled = !(item.itemState & ODS_DISABLED);
    const bool active = (item.CtlID == PauseId && pausedAt_) || (item.CtlID == MuteId && muted_) ||
        (item.CtlID == BackId && autoDirection_ < 0) || (item.CtlID == ForwardId && autoDirection_ > 0) ||
        (item.CtlID == TrimId && trimVisible_);
    POINT pointer{};
    const bool hover = enabled && GetCursorPos(&pointer) && WindowFromPoint(pointer) == item.hwndItem;
    const bool pressed = enabled && (item.itemState & ODS_SELECTED);
    const bool focused = enabled && (item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT);
    const bool highContrast = style_.HighContrast();
    const auto base = highContrast ? GetSysColor(COLOR_WINDOW) : Rgb(Shade);
    Fill(dc, rect, base);
    if (hover || pressed || focused || active) {
        const auto fill = highContrast ? GetSysColor(COLOR_HIGHLIGHT) : Rgb(pressed ? Pressed : active ? Active : Hover);
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc, fill);
        const int radius = style_.Px(10);
        RoundRect(dc, rect.left + 1, rect.top + 1, rect.right - 1, rect.bottom - 1, radius, radius);
    }
    const bool silent = item.CtlID == MuteId && (muted_ || !recordAudio_);
    const bool paused = item.CtlID == PauseId && pausedAt_;
    const auto primary = mode_ == LiveMode::Record ? RecordRed : Accent;
    const auto color = highContrast ? GetSysColor(!enabled ? COLOR_GRAYTEXT : hover || pressed || focused || active
                                                                       ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT)
        : Rgb(!enabled ? Disabled : item.CtlID == CompleteId ? primary : active ? AccentHover : Text);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    if (frameRate) {
        SelectObject(dc, recordFont_ ? recordFont_ : GetStockObject(DEFAULT_GUI_FONT));
        wchar_t label[24]{};
        swprintf_s(label, L"%u FPS", fps_);
        auto text = rect;
        if (enabled && rect.right - rect.left > style_.Px(56)) {
            text.right -= style_.Px(20);
            DrawToolbarGlyph(dc, iconFont_, ToolbarGlyph::ChevronDown, {text.right, rect.top, rect.right, rect.bottom});
        }
        DrawTextW(dc, label, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
    } else {
        auto glyph = spec->glyph;
        if (silent) glyph = ToolbarGlyph::VolumeOff;
        if (paused) glyph = ToolbarGlyph::Play;
        if (mode_ == LiveMode::Record && item.CtlID == CompleteId && recording_) glyph = ToolbarGlyph::StopRecording;
        if (scrollDirection_ == ScrollDirection::Vertical) {
            if (item.CtlID == BackId) glyph = ToolbarGlyph::ArrowUp;
            if (item.CtlID == ForwardId) glyph = ToolbarGlyph::ArrowDown;
        }
        DrawToolbarGlyph(dc, iconFont_, glyph, rect);
    }
    RestoreDC(dc, saved);
}

void LiveCaptureControls::Update(std::wstring text) {
    if (!window_ || scrollStatus_ == text) return;
    scrollStatus_ = std::move(text);
    InvalidateReadout();
}

void LiveCaptureControls::UpdateScrollPreview(RectPx bounds, RectPx viewport, std::shared_ptr<const CpuImage> preview) {
    if (!window_) return;
    if (bounds != scrollBounds_) {
        scrollBounds_ = bounds;
        InvalidateReadout();
    }
    const bool moved = viewport != scrollViewport_;
    scrollViewport_ = viewport;
    if (preview && preview->Valid()) {
        preview_ = std::move(preview);
        previewBounds_ = bounds;
        if (previewWindow_ && !IsWindowVisible(previewWindow_)) ShowWindow(previewWindow_, SW_SHOWNOACTIVATE);
        if (previewWindow_) InvalidateRect(previewWindow_, nullptr, FALSE);
    } else if (moved && previewWindow_) {
        InvalidateRect(previewWindow_, nullptr, FALSE);
    }
}

/// Stop the displayed clock and prevent a second terminal action.
void LiveCaptureControls::SetEnding(const wchar_t* status) noexcept {
    ending_ = true;
    if (!window_) return;
    KillTimer(window_, ClockTimer);
    if (mode_ == LiveMode::Record) {
        if (frame_ && GetCapture() == frame_) ReleaseCapture();
        PositionCaptureFrame();
    }
    wcsncpy_s(endingStatus_, status, _TRUNCATE);
    InvalidateReadout();
    for (const UINT id : {CompleteId, CancelId, BackId, ForwardId, TrimId, StartTrim, EndTrim, PauseId, MuteId, MoveId, FpsId}) {
        if (const auto control = GetDlgItem(window_, id)) EnableWindow(control, FALSE);
    }
}

void LiveCaptureControls::SetAutoRunning(int direction) noexcept {
    if (!window_ || mode_ != LiveMode::Scroll || direction == autoDirection_) return;
    autoDirection_ = direction;
    SetButtonHint(BackId, direction < 0 ? L"暂停自动滚动" : AutoHint(scrollDirection_, false));
    SetButtonHint(ForwardId, direction > 0 ? L"暂停自动滚动" : AutoHint(scrollDirection_, true));
}

void LiveCaptureControls::SetPaused(bool paused) {
    if (!window_ || ending_ || !firstFrame_ || paused == (pausedAt_ != 0)) return;
    const auto now = GetTickCount64();
    if (paused) pausedAt_ = now;
    else {
        pausedTime_ += now - pausedAt_;
        pausedAt_ = 0;
    }
    SetButtonHint(PauseId, paused ? L"继续录制" : L"暂停录制");
    InvalidateReadout();
}

void LiveCaptureControls::SetMuted(bool muted) {
    if (window_ && recordAudio_ && !ending_) {
        muted_ = muted;
        SetButtonHint(MuteId, muted ? L"取消静音" : L"静音");
    }
}

void LiveCaptureControls::Close() {
    if (tooltip_) DestroyWindow(std::exchange(tooltip_, nullptr));
    if (frame_) DestroyWindow(std::exchange(frame_, nullptr));
    if (previewWindow_) DestroyWindow(std::exchange(previewWindow_, nullptr));
    if (window_) DestroyWindow(window_);
    if (recordFont_) DeleteObject(std::exchange(recordFont_, nullptr));
    if (iconFont_) DeleteObject(std::exchange(iconFont_, nullptr));
    preview_.reset();
    scrollBounds_ = {};
    scrollViewport_ = {};
    previewBounds_ = {};
    scrollStatus_.clear();
    trimVisible_ = false;
    autoDirection_ = 0;
    firstFrame_ = 0;
    pausedAt_ = 0;
    pausedTime_ = 0;
    muted_ = false;
    excluded_ = false;
    frameExcluded_ = false;
    recording_ = false;
    dragPointer_.reset();
    previousForeground_ = nullptr;
    resizeEdges_ = 0;
}

void LiveCaptureControls::BeginRecording() {
    if (!window_ || ending_ || mode_ != LiveMode::Record || recording_) return;
    recording_ = true;
    if (frame_ && GetCapture() == frame_) ReleaseCapture();
    PositionCaptureFrame();
    RECT client{};
    GetClientRect(window_, &client);
    const auto toolbar = ToolbarPlacement(workArea_, captureRegion_, {client.right, client.bottom}, GetDpiForWindow(window_), excluded_);
    if (toolbar.Empty()) ShowWindow(window_, SW_HIDE);
    else SetWindowPos(window_, HWND_TOPMOST, toolbar.left, toolbar.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    SetButtonHint(CompleteId, L"结束录制并查看");
    EnableWindow(GetDlgItem(window_, FpsId), FALSE);
    if (recordAudio_) EnableWindow(GetDlgItem(window_, MuteId), TRUE);
    InvalidateReadout();
}

/// Begin displaying elapsed time after the recorder accepts its first frame.
void LiveCaptureControls::StartClock(ULONGLONG firstFrame) {
    if (!window_ || ending_ || !recording_ || !IsWindowVisible(window_)) return;
    firstFrame_ = firstFrame;
    EnableWindow(GetDlgItem(window_, PauseId), TRUE);
    InvalidateReadout();
    SetTimer(window_, ClockTimer, 250, nullptr);
}

void LiveCaptureControls::InvalidateReadout() const {
    const auto bounds = NativeRect(toolbarReadout_);
    InvalidateRect(window_, &bounds, FALSE);
}

void LiveCaptureControls::ShowScrollPreview(RectPx work) {
    const int gap = style_.Px(10);
    const int width = std::min(style_.Px(192), work.Width());
    const int height = std::min(style_.Px(300), work.Height());
    const int x = std::clamp(captureRegion_.left, work.left, work.right - width);
    const int y = std::clamp(captureRegion_.top, work.top, work.bottom - height);
    RECT toolbar{};
    if (IsWindowVisible(window_)) GetWindowRect(window_, &toolbar);
    const PointPx candidates[]{{captureRegion_.right + gap, y}, {captureRegion_.left - gap - width, y},
                               {x, captureRegion_.bottom + gap}, {x, captureRegion_.top - gap - height}};
    RectPx bounds;
    for (const auto point : candidates) {
        const RectPx candidate{point.x, point.y, point.x + width, point.y + height};
        if (Intersect(candidate, work) == candidate && Intersect(candidate, captureRegion_).Empty() &&
            Intersect(candidate, ScreenRect(toolbar)).Empty()) {
            bounds = candidate;
            break;
        }
    }
    const bool needsExclusion = bounds.Empty();
    if (needsExclusion) bounds = {work.right - width, work.top, work.right, work.top + height};
    WNDCLASSW cls{};
    cls.lpfnWndProc = PreviewProc;
    cls.hInstance = instance_;
    cls.lpszClassName = PreviewClass;
    RegisterClassW(&cls);
    previewWindow_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        PreviewClass, L"长截图预览", WS_POPUP, bounds.left, bounds.top, bounds.Width(), bounds.Height(),
        owner_, nullptr, instance_, this);
    if (!previewWindow_) return;
    const bool excluded = SetWindowDisplayAffinity(previewWindow_, WDA_EXCLUDEFROMCAPTURE) != FALSE;
    if ((needsExclusion && !excluded) || !SetLayeredWindowAttributes(previewWindow_, 0, 255, LWA_ALPHA)) {
        DestroyWindow(std::exchange(previewWindow_, nullptr));
    }
}

LRESULT CALLBACK LiveCaptureControls::PreviewProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        auto* self = static_cast<LiveCaptureControls*>(create->lpCreateParams);
        self->previewWindow_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    const auto self = reinterpret_cast<LiveCaptureControls*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_ERASEBKGND) return TRUE;
    if (self && message == WM_PAINT) {
        self->PaintPreview();
        return 0;
    }
    if (self && message == WM_NCDESTROY) self->previewWindow_ = nullptr;
    return DefWindowProcW(window, message, wParam, lParam);
}

void LiveCaptureControls::PaintPreview() {
    PAINTSTRUCT paint{};
    const auto dc = BeginPaint(previewWindow_, &paint);
    RECT client{};
    GetClientRect(previewWindow_, &client);
    const int border = style_.Px(2);
    Fill(dc, client, Rgb(capture_ui::Accent));
    InflateRect(&client, -border, -border);
    Fill(dc, client, Rgb(capture_ui::Shade));
    if (preview_ && !previewBounds_.Empty() && client.right > client.left && client.bottom > client.top) {
        const auto& image = *preview_;
        const auto scale = std::min((client.right - client.left) / static_cast<double>(image.width),
                                    (client.bottom - client.top) / static_cast<double>(image.height));
        const int width = std::max(1, static_cast<int>(image.width * scale));
        const int height = std::max(1, static_cast<int>(image.height * scale));
        const int left = (client.left + client.right - width) / 2;
        const int top = (client.top + client.bottom - height) / 2;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = image.width;
        info.bmiHeader.biHeight = -image.height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        StretchDIBits(dc, left, top, width, height, 0, 0, image.width, image.height,
                      image.bytes.data(), &info, DIB_RGB_COLORS, SRCCOPY);
        const auto visible = Intersect(previewBounds_, scrollViewport_);
        if (!visible.Empty()) {
            const auto x = [&](int position) { return left + MulDiv(position - previewBounds_.left, width, previewBounds_.Width()); };
            const auto y = [&](int position) { return top + MulDiv(position - previewBounds_.top, height, previewBounds_.Height()); };
            const int x1 = x(visible.left), x2 = std::max(x1 + 1, x(visible.right));
            const int y1 = y(visible.top), y2 = std::max(y1 + 1, y(visible.bottom));
            const auto green = RGB(138, 226, 153);
            Fill(dc, {x1, y1, x2, std::min(y1 + border, y2)}, green);
            Fill(dc, {x1, std::max(y1, y2 - border), x2, y2}, green);
            Fill(dc, {x1, y1, std::min(x1 + border, x2), y2}, green);
            Fill(dc, {std::max(x1, x2 - border), y1, x2, y2}, green);
        }
    }
    EndPaint(previewWindow_, &paint);
}

LRESULT CALLBACK LiveCaptureControls::Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        auto* target = static_cast<LiveCaptureControls*>(create->lpCreateParams);
        target->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(target));
    }
    const auto self = reinterpret_cast<LiveCaptureControls*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    const bool record = self->mode_ == LiveMode::Record;
    if (message == WM_ERASEBKGND) return TRUE;
    if (record && message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_DRAWITEM) {
        const auto item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (item && item->CtlType == ODT_BUTTON) {
            self->DrawToolbarButton(*item);
            return TRUE;
        }
    }
    if (const auto result = self->style_.Handle(message, wParam, lParam)) return *result;
    switch (message) {
    case WM_CREATE:
        self->style_.Attach(window, record ? 0 : CompleteId);
        self->RefreshFonts();
        self->CreateToolbarButtons();
        self->LayoutToolbar();
        return 0;
    case WM_SIZE:
        self->LayoutToolbar();
        InvalidateRect(window, nullptr, TRUE);
        return 0;
    case WM_DPICHANGED:
        self->style_.ApplyDpi(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        self->RefreshFonts();
        self->LayoutToolbar();
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        [[fallthrough]];
    case WM_WINDOWPOSCHANGED:
        if (!self->excluded_ && !self->CanResizeRegion() && IsWindowVisible(window)) {
            RECT bounds{};
            GetWindowRect(window, &bounds);
            if (!Intersect(self->captureRegion_, ScreenRect(bounds)).Empty()) {
                ShowWindow(window, SW_HIDE);
            }
        }
        break;
    case WM_MOVING:
        if (!self->excluded_) {
            const auto bounds = reinterpret_cast<RECT*>(lParam);
            if (!Intersect(self->captureRegion_, ScreenRect(*bounds)).Empty()) {
                GetWindowRect(window, bounds);
                return TRUE;
            }
        }
        break;
    case WM_TIMER:
        if (wParam == ClockTimer) {
            self->InvalidateReadout();
            return 0;
        }
        break;
    case WM_COMMAND:
        if (self->ending_) return 0;
        if (LOWORD(wParam) == CompleteId) {
            if (record) self->action_(self->recording_ ? LiveControl::Complete : LiveControl::StartRecording, 0, 0);
            else self->action_(LiveControl::Complete,
                static_cast<int>(GetDlgItemInt(window, StartTrim, nullptr, FALSE)),
                static_cast<int>(GetDlgItemInt(window, EndTrim, nullptr, FALSE)));
        }
        if (LOWORD(wParam) == CancelId || LOWORD(wParam) == IDCANCEL) self->action_(LiveControl::Cancel, 0, 0);
        if (LOWORD(wParam) == BackId || LOWORD(wParam) == ForwardId) {
            self->action_(LiveControl::ToggleAuto, LOWORD(wParam) == BackId ? -1 : 1, 0);
        }
        if (LOWORD(wParam) == TrimId) self->ToggleTrim();
        if (LOWORD(wParam) == FpsId) self->ChooseFrameRate();
        if (LOWORD(wParam) == PauseId && self->firstFrame_) self->action_(LiveControl::TogglePause, 0, 0);
        if (LOWORD(wParam) == MuteId && self->recordAudio_ && self->recording_) self->action_(LiveControl::ToggleMute, 0, 0);
        return 0;
    case WM_CLOSE:
        if (!self->ending_) self->action_(LiveControl::Cancel, 0, 0);
        return 0;
    case WM_PAINT:
        self->PaintToolbar();
        return 0;
    case WM_NCDESTROY:
        KillTimer(window, ClockTimer);
        self->window_ = nullptr;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
