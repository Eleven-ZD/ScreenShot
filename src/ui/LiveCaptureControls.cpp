#include "ui/LiveCaptureControls.h"
#include "ui/ContextMenu.h"
#include "ui/CaptureUiStyle.h"

#include <algorithm>
#include <cwchar>

namespace screenshot {
namespace {
constexpr wchar_t ClassName[] = L"ScreenshotTool.LiveControl";
constexpr UINT CompleteId = 1, CancelId = 2, AutoId = 3, StartTrim = 4, EndTrim = 5;
constexpr UINT StatusId = 6, NoteId = 7, ClockId = 8, StartLabel = 9, EndLabel = 10;
constexpr UINT_PTR ClockTimer = 1;
}

LiveCaptureControls::~LiveCaptureControls() { Close(); }

HRESULT LiveCaptureControls::Show(LiveMode mode, const LiveCaptureRequest& request,
                                  bool autoAvailable, Action action) {
    Close();
    ending_ = false;
    mode_ = mode;
    autoAvailable_ = autoAvailable;
    action_ = std::move(action);
    captureRegion_ = request.region;

    WNDCLASSW cls{};
    cls.lpfnWndProc = Proc;
    cls.hInstance = instance_;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = ClassName;
    RegisterClassW(&cls);

    constexpr DWORD flags = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    constexpr DWORD exFlags = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    const auto px = [&](int dip) { return capture_ui::ToPixels(dip, request.monitor.dpi); };
    auto work = request.monitor.bounds;
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(request.monitor.handle, &info)) {
        work = {info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom};
    }
    RECT outer{0, 0, px(390), px(mode == LiveMode::Scroll ? 370 : 127)};
    AdjustWindowRectExForDpi(&outer, flags, FALSE, exFlags, request.monitor.dpi);
    const int width = std::min(work.Width(), static_cast<int>(outer.right - outer.left));
    const int height = std::min(work.Height(), static_cast<int>(outer.bottom - outer.top));
    const auto region = request.region;
    const int x = std::clamp(region.right + px(8), work.left, work.right - width);
    const int y = std::clamp(region.top, work.top, work.bottom - height);
    window_ = CreateWindowExW(exFlags, ClassName, mode == LiveMode::Scroll ? L"长截图" : L"屏幕录制",
                              flags, x, y, width, height, owner_, nullptr, instance_, this);
    if (!window_) return LastErrorResult();

    excluded_ = SetWindowDisplayAffinity(window_, WDA_EXCLUDEFROMCAPTURE) != FALSE;
    if (!excluded_) {
        const RectPx alternatives[]{
            {work.left, work.top, std::min(work.right, region.left), work.bottom},
            {std::max(work.left, region.right), work.top, work.right, work.bottom},
            {work.left, work.top, work.right, std::min(work.bottom, region.top)},
            {work.left, std::max(work.top, region.bottom), work.right, work.bottom}
        };
        for (const auto area : alternatives) {
            if (area.Width() >= width && area.Height() >= height) {
                SetWindowPos(window_, HWND_TOPMOST, area.left, area.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                return S_OK;
            }
        }
        return S_FALSE;
    }
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    return S_OK;
}

void LiveCaptureControls::Update(std::wstring text, std::shared_ptr<const CpuImage> preview) {
    if (!window_) return;
    SetDlgItemTextW(window_, StatusId, text.c_str());
    if (preview && preview->Valid()) {
        preview_ = std::move(preview);
        InvalidateRect(window_, nullptr, TRUE);
    }
}

/// Stop the displayed clock and prevent a second terminal action.
void LiveCaptureControls::SetEnding(const wchar_t* status) noexcept {
    ending_ = true;
    if (!window_) return;
    KillTimer(window_, ClockTimer);
    SetDlgItemTextW(window_, StatusId, status);
    for (const UINT id : {CompleteId, CancelId, AutoId, StartTrim, EndTrim}) {
        if (const auto control = GetDlgItem(window_, id)) EnableWindow(control, FALSE);
    }
}

void LiveCaptureControls::SetAutoRunning(bool running) noexcept {
    if (window_ && autoAvailable_) SetDlgItemTextW(window_, AutoId, running ? L"暂停自动滚动" : L"自动滚动");
}

void LiveCaptureControls::Close() {
    if (window_) DestroyWindow(window_);
    preview_.reset();
    firstFrame_ = 0;
    excluded_ = false;
}

/// Begin displaying elapsed time after the recorder accepts its first frame.
void LiveCaptureControls::StartClock(ULONGLONG firstFrame) {
    if (!window_ || ending_ || !IsWindowVisible(window_)) return;
    firstFrame_ = firstFrame;
    SetDlgItemTextW(window_, StatusId, L"正在录制");
    UpdateClock();
    SetTimer(window_, ClockTimer, 250, nullptr);
}

void LiveCaptureControls::UpdateClock() const {
    if (!firstFrame_) return;
    const auto seconds = (GetTickCount64() - firstFrame_) / 1000;
    wchar_t clock[32]{};
    swprintf_s(clock, L"%02llu:%02llu:%02llu", seconds / 3600, seconds / 60 % 60, seconds % 60);
    SetDlgItemTextW(window_, ClockId, clock);
}

/// Position shared dark controls for the current window DPI.
void LiveCaptureControls::Layout() {
    RECT client{};
    GetClientRect(window_, &client);
    const auto px = [&](int dip) { return style_.Px(dip); };
    const int margin = px(12);
    const int width = std::max(1, static_cast<int>(client.right) - 2 * margin);
    const auto move = [&](UINT id, int x, int y, int w, int h) {
        if (const auto control = GetDlgItem(window_, id)) MoveWindow(control, x, y, std::max(1, w), h, TRUE);
    };
    const bool record = mode_ == LiveMode::Record;
    move(StatusId, margin, px(12), width - (record ? px(94) : 0), px(22));
    move(ClockId, margin + width - px(88), px(12), px(88), px(22));
    const int gap = px(7);
    const int count = autoAvailable_ ? 3 : 2;
    const int column = (width - (count - 1) * gap) / count;
    move(CompleteId, margin, px(39), column, px(31));
    move(CancelId, margin + column + gap, px(39), column, px(31));
    move(AutoId, margin + 2 * (column + gap), px(39), column, px(31));
    move(NoteId, margin, px(77), width, px(20));
    move(StartLabel, margin, px(106), px(66), px(23));
    move(StartTrim, margin + px(67), px(104), px(58), px(26));
    move(EndLabel, margin + px(146), px(106), px(66), px(23));
    move(EndTrim, margin + px(213), px(104), px(58), px(26));
}

/// Paint the most recent long-screenshot thumbnail without changing its aspect ratio.
void LiveCaptureControls::PaintPreview() {
    PAINTSTRUCT paint{};
    const auto dc = BeginPaint(window_, &paint);
    if (preview_) {
        RECT client{};
        GetClientRect(window_, &client);
        const int margin = style_.Px(12);
        const int top = style_.Px(142);
        const int usableWidth = static_cast<int>(client.right) - 2 * margin;
        const int usableHeight = static_cast<int>(client.bottom) - top - margin;
        if (usableWidth > 0 && usableHeight > 0) {
            const auto& image = *preview_;
            const double scale = std::min(usableWidth / static_cast<double>(image.width),
                                          usableHeight / static_cast<double>(image.height));
            const int width = std::max(1, static_cast<int>(image.width * scale));
            const int height = std::max(1, static_cast<int>(image.height * scale));
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = image.width;
            info.bmiHeader.biHeight = -image.height;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            StretchDIBits(dc, margin + (usableWidth - width) / 2, top, width, height, 0, 0, image.width, image.height,
                          image.bytes.data(), &info, DIB_RGB_COLORS, SRCCOPY);
        }
    }
    EndPaint(window_, &paint);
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
    if (const auto result = self->style_.Handle(message, wParam, lParam)) return *result;
    switch (message) {
    case WM_CREATE: {
        self->style_.Attach(window, CompleteId);
        const bool scroll = self->mode_ == LiveMode::Scroll;
        self->style_.Control(L"STATIC", L"正在取得画面…", SS_LEFT | SS_ENDELLIPSIS, StatusId);
        if (!scroll) self->style_.Control(L"STATIC", L"00:00:00", SS_RIGHT, ClockId);
        self->style_.Button(scroll ? L"完成长截图" : L"停止并查看", CompleteId);
        self->style_.Button(L"取消并返回", CancelId);
        self->style_.Control(L"STATIC", L"取消会丢弃本次采集并返回截图编辑。", SS_LEFT | SS_ENDELLIPSIS, NoteId);
        if (scroll) {
            if (self->autoAvailable_) self->style_.Button(L"自动滚动", AutoId);
            self->style_.Control(L"STATIC", L"裁开头", SS_LEFT, StartLabel);
            InstallEditContextMenu(self->style_.Control(L"EDIT", L"0", WS_TABSTOP | ES_NUMBER, StartTrim));
            self->style_.Control(L"STATIC", L"裁末尾", SS_LEFT, EndLabel);
            InstallEditContextMenu(self->style_.Control(L"EDIT", L"0", WS_TABSTOP | ES_NUMBER, EndTrim));
        }
        self->Layout();
        return 0;
    }
    case WM_SIZE:
        self->Layout();
        InvalidateRect(window, nullptr, TRUE);
        return 0;
    case WM_DPICHANGED:
        self->style_.ApplyDpi(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        self->Layout();
        [[fallthrough]];
    case WM_WINDOWPOSCHANGED:
        if (!self->excluded_ && IsWindowVisible(window)) {
            RECT bounds{};
            GetWindowRect(window, &bounds);
            if (!Intersect(self->captureRegion_, {bounds.left, bounds.top, bounds.right, bounds.bottom}).Empty()) {
                ShowWindow(window, SW_HIDE);
            }
        }
        break;
    case WM_TIMER:
        if (wParam == ClockTimer) {
            self->UpdateClock();
            return 0;
        }
        break;
    case WM_COMMAND:
        if (self->ending_) return 0;
        if (LOWORD(wParam) == CompleteId) self->action_(LiveControl::Complete,
            static_cast<int>(GetDlgItemInt(window, StartTrim, nullptr, FALSE)),
            static_cast<int>(GetDlgItemInt(window, EndTrim, nullptr, FALSE)));
        if (LOWORD(wParam) == CancelId || LOWORD(wParam) == IDCANCEL) self->action_(LiveControl::Cancel, 0, 0);
        if (LOWORD(wParam) == AutoId) self->action_(LiveControl::ToggleAuto, 0, 0);
        return 0;
    case WM_CLOSE:
        if (!self->ending_) self->action_(LiveControl::Cancel, 0, 0);
        return 0;
    case WM_PAINT:
        self->PaintPreview();
        return 0;
    case WM_NCDESTROY:
        KillTimer(window, ClockTimer);
        self->window_ = nullptr;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
