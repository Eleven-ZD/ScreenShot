#include "ui/AnnotationToolbar.h"

#include <windowsx.h>
#include <commctrl.h>
#include <imm.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <array>

namespace screenshot {
namespace {

constexpr wchar_t ToolbarClass[] = L"ScreenshotTool.Toolbar";
constexpr wchar_t TextClass[] = L"ScreenshotTool.TextInput";
constexpr UINT FirstButton = 200;

struct Button {
    EditorAction action;
    const wchar_t* title;
    int width;
};

constexpr Button Buttons[] = {
    {EditorAction::Select, L"选区", 48}, {EditorAction::Rectangle, L"矩形", 48},
    {EditorAction::Ellipse, L"椭圆", 48}, {EditorAction::Arrow, L"箭头", 48},
    {EditorAction::Pen, L"画笔", 48}, {EditorAction::Highlighter, L"荧光", 48},
    {EditorAction::Text, L"文字", 48}, {EditorAction::Number, L"序号", 48},
    {EditorAction::Mosaic, L"马赛克", 62}, {EditorAction::Undo, L"撤销", 48},
    {EditorAction::Redo, L"重做", 48}, {EditorAction::Copy, L"复制", 48},
    {EditorAction::Save, L"保存", 48}, {EditorAction::QuickSave, L"快存", 48},
    {EditorAction::Pin, L"贴图", 48},
#ifdef SCREENSHOT_FULL
    {EditorAction::Recognize, L"识字", 48}, {EditorAction::ScanCode, L"扫码", 48},
#endif
    {EditorAction::Scroll, L"长截图", 62}, {EditorAction::Record, L"录屏", 48},
    {EditorAction::Close, L"关闭", 48}
};

HWND MakeControl(HWND parent, const wchar_t* type, const wchar_t* text, DWORD style, RECT bounds, UINT id) {
    HWND control = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
        parent, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
        reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE)), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return control;
}

}

AnnotationToolbar::AnnotationToolbar(HINSTANCE instance, HWND owner, std::function<void(EditorAction)> action)
    : instance_(instance), owner_(owner), action_(std::move(action)) {}

AnnotationToolbar::~AnnotationToolbar() { Close(); }

void AnnotationToolbar::Show(RectPx selection, bool editingPin) {
    if (selection.Empty()) {
        return;
    }
    editingPin_ = editingPin;
    const RECT bounds{selection.left, selection.top, selection.right, selection.bottom};
    const auto monitor = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    UINT dpi = 96;
    UINT verticalDpi{};
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &verticalDpi);
    const auto dip = [dpi](int value) { return MulDiv(value, dpi, 96); };
    constexpr size_t Count = std::size(Buttons);
    const RectPx work{info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom};
    const int available = std::max(dip(200), work.Width());
    int width = dip(8);
    int height = dip(38);
    for (const auto& button : Buttons) {
        width += dip(button.width);
    }
    if (width > available) {
        width = available;
        height = dip(70);
    }
    const int left = std::clamp(selection.left, work.left, std::max(work.left, work.right - width));
    const int below = selection.bottom + dip(6);
    const int top = below + height <= work.bottom
        ? below : std::max(work.top, selection.top - height - dip(6));

    if (!window_) {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = instance_;
        windowClass.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = ToolbarClass;
        RegisterClassW(&windowClass);
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            ToolbarClass, L"截图标注", WS_POPUP | WS_BORDER, left, top, width, height,
            owner_, nullptr, instance_, this);
    }
    if (!window_) {
        return;
    }
    int x = dip(4);
    int y = dip(4);
    for (size_t i = 0; i < Count; ++i) {
        const auto& button = Buttons[i];
        const int w = dip(button.width - 2);
        const int h = dip(28);
        if (x + w > width - dip(4)) {
            x = dip(4);
            y += dip(32);
        }
        const UINT id = FirstButton + static_cast<UINT>(i);
        HWND item = GetDlgItem(window_, id);
        if (!item) {
            item = MakeControl(window_, L"BUTTON", button.title, BS_PUSHBUTTON,
                               {x, y, x + w, y + h}, id);
        } else {
            MoveWindow(item, x, y, w, h, TRUE);
        }
        if (button.action == EditorAction::Pin) {
            SetWindowTextW(item, editingPin_ ? L"应用" : L"贴图");
        }
        x += w + dip(2);
    }
    SetWindowPos(window_, HWND_TOPMOST, left, top, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void AnnotationToolbar::ShowText(PointPx anchor, std::function<void(std::wstring)> submit) {
    if (textWindow_) {
        return;
    }
    submit_ = std::move(submit);
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = TextProc;
    windowClass.hInstance = instance_;
    windowClass.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = TextClass;
    RegisterClassW(&windowClass);
    const POINT point{anchor.x, anchor.y};
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &info);
    const RectPx work{info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom};
    const int x = std::clamp(anchor.x, work.left, std::max(work.left, work.right - 390));
    const int y = std::clamp(anchor.y, work.top, std::max(work.top, work.bottom - 105));
    textWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, TextClass, L"添加文字",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, x, y, 390, 105, owner_, nullptr, instance_, this);
    if (textWindow_) {
        ShowWindow(textWindow_, SW_SHOW);
        SetForegroundWindow(textWindow_);
        SetFocus(edit_);
    }
}

void AnnotationToolbar::Close() noexcept {
    if (textWindow_) {
        DestroyWindow(textWindow_);
    }
    if (window_) {
        DestroyWindow(window_);
    }
    textWindow_ = nullptr;
    window_ = nullptr;
    submit_ = {};
}

LRESULT CALLBACK AnnotationToolbar::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (message == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    const auto self = reinterpret_cast<AnnotationToolbar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    const UINT id = LOWORD(wParam);
    if (self && message == WM_COMMAND && id >= FirstButton && id < FirstButton + std::size(Buttons)) {
        self->action_(Buttons[id - FirstButton].action);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK AnnotationToolbar::TextProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<AnnotationToolbar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self && message == WM_CREATE) {
        self->edit_ = MakeControl(window, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
                                 {10, 16, 290, 45}, 0);
        SendMessageW(self->edit_, EM_SETLIMITTEXT, 512, 0);
        MakeControl(window, L"BUTTON", L"添加", WS_TABSTOP | BS_DEFPUSHBUTTON, {299, 16, 368, 45}, IDOK);
        SetWindowSubclass(self->edit_, [](HWND item, UINT msg, WPARAM key, LPARAM data, UINT_PTR, DWORD_PTR) -> LRESULT {
            if (msg == WM_KEYDOWN && (key == VK_RETURN || key == VK_ESCAPE)) {
                if (const HIMC input = ImmGetContext(item)) {
                    const LONG composition = ImmGetCompositionStringW(input, GCS_COMPSTR, nullptr, 0);
                    ImmReleaseContext(item, input);
                    if (composition > 0) return DefSubclassProc(item, msg, key, data);
                }
                PostMessageW(GetParent(item), WM_COMMAND, key == VK_RETURN ? IDOK : IDCANCEL, 0);
                return 0;
            }
            return DefSubclassProc(item, msg, key, data);
        }, 1, 0);
        return 0;
    }
    if (self && (message == WM_CLOSE || (message == WM_COMMAND &&
                                        (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)))) {
        std::wstring text;
        if (message == WM_COMMAND && LOWORD(wParam) == IDOK) {
            const auto length = GetWindowTextLengthW(self->edit_);
            text.resize(static_cast<size_t>(length) + 1);
            text.resize(static_cast<size_t>(GetWindowTextW(self->edit_, text.data(), length + 1)));
        }
        auto submit = std::move(self->submit_);
        DestroyWindow(window);
        if (submit) {
            submit(std::move(text));
        }
        return 0;
    }
    if (self && message == WM_NCDESTROY) {
        self->textWindow_ = nullptr;
        self->edit_ = nullptr;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
