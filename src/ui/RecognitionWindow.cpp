#include "ui/RecognitionWindow.h"
#include "io/ClipboardImage.h"
#include "ui/ContextMenu.h"

#include <commctrl.h>

#include <algorithm>
#include <string_view>

namespace screenshot {
namespace {

constexpr wchar_t ClassName[] = L"ScreenshotTool.Recognition";
constexpr UINT ResultText = 201;
constexpr UINT ResultStatus = 202;
constexpr UINT SelectAll = 203;
constexpr UINT CopyAllButton = 204;

/// Convert line breaks for display in a multiline Win32 EDIT.
std::wstring EditText(std::wstring_view source) {
    std::wstring display;
    display.reserve(source.size());
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == L'\n' && (i == 0 || source[i - 1] != L'\r')) display += L'\r';
        display += source[i];
    }
    return display;
}

}

RecognitionWindow::~RecognitionWindow() {
    if (window_) DestroyWindow(window_);
}

void RecognitionWindow::Show(const RecognitionResult& result, std::function<void()> closed) {
    if (!window_) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Proc;
        cls.hInstance = instance_;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = ClassName;
        RegisterClassW(&cls);
        constexpr DWORD flags = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        constexpr DWORD exFlags = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        const auto bounds = AppWindowBounds({570, 380}, flags, exFlags);
        window_ = CreateWindowExW(exFlags, ClassName, L"识别结果", flags,
            bounds.left, bounds.top, bounds.Width(), bounds.Height(), owner_, nullptr, instance_, this);
    }
    if (!window_) return;
    closed_ = std::move(closed);
    const bool qr = result.kind == RecognitionKind::Qr;
    resultText_ = result.text;
    SetWindowTextW(window_, qr ? L"二维码识别结果" : L"文字识别结果");
    SetWindowTextW(text_, EditText(resultText_).c_str());
    const bool available = !resultText_.empty();
    EnableWindow(GetDlgItem(window_, SelectAll), available);
    EnableWindow(GetDlgItem(window_, CopyAllButton), available);
    SetDlgItemTextW(window_, ResultStatus, available ? L"Ctrl+C 复制选中内容，未选中时复制全部。"
        : qr ? L"未识别到二维码内容。" : L"未识别到可复制的文字。");
    ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window_);
    SetFocus(available ? text_ : GetDlgItem(window_, IDCANCEL));
}

/// Let the text area expand while keeping actions at the window edge.
void RecognitionWindow::Layout(HWND window) {
    RECT client{};
    GetClientRect(window, &client);
    const int margin = style_.Px(16);
    const int buttonHeight = style_.Px(32);
    const int footer = std::max(margin, static_cast<int>(client.bottom) - margin - buttonHeight);
    const int status = std::max(margin, footer - style_.Px(25));
    const int width = std::max(1, static_cast<int>(client.right) - margin * 2);
    const auto move = [&](UINT id, int x, int y, int w, int h) {
        if (const auto control = GetDlgItem(window, id)) MoveWindow(control, x, y, std::max(1, w), std::max(1, h), TRUE);
    };
    move(ResultText, margin, margin, width, status - margin - style_.Px(8));
    move(ResultStatus, margin, status, width, style_.Px(22));
    const int right = client.right - margin;
    move(SelectAll, margin, footer, style_.Px(78), buttonHeight);
    move(IDCANCEL, right - style_.Px(182), footer, style_.Px(74), buttonHeight);
    move(CopyAllButton, right - style_.Px(100), footer, style_.Px(100), buttonHeight);
}

/// Copy the result itself and give feedback without interrupting selection.
void RecognitionWindow::CopyAll() {
    if (resultText_.empty()) return;
    const auto result = TryWriteClipboardText(window_, resultText_);
    SetDlgItemTextW(window_, ResultStatus, SUCCEEDED(result)
        ? L"已复制全部内容。" : L"剪贴板正在使用，请重试。");
}

/// Handle result shortcuts from the text field and footer controls.
LRESULT CALLBACK RecognitionWindow::ResultShortcutProc(HWND control, UINT message, WPARAM wParam, LPARAM lParam,
                                                        UINT_PTR id, DWORD_PTR data) {
    const auto self = reinterpret_cast<RecognitionWindow*>(data);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(control, ResultShortcutProc, id);
    if (message == WM_KEYDOWN && wParam == VK_ESCAPE) {
        PostMessageW(GetParent(control), WM_CLOSE, 0, 0);
        return 0;
    }

    const bool copyKey = message == WM_KEYDOWN && wParam == 'C' && (GetKeyState(VK_CONTROL) & 0x8000);
    const bool copyChar = message == WM_CHAR && wParam == ('C' - '@');
    if (copyKey || copyChar) {
        DWORD first{}, last{};
        if (control == self->text_) {
            SendMessageW(control, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
        }
        if (first == last) {
            if (copyKey) self->CopyAll();
            return 0;
        }
    }
    return DefSubclassProc(control, message, wParam, lParam);
}

LRESULT CALLBACK RecognitionWindow::Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<RecognitionWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    if (const auto styled = self->style_.Handle(message, wParam, lParam)) return *styled;
    switch (message) {
    case WM_CREATE:
        self->style_.Attach(window, CopyAllButton);
        self->text_ = self->style_.Control(L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_LEFT |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | ES_NOHIDESEL, ResultText);
        if (!self->text_) return -1;
        InstallEditContextMenu(self->text_);
        self->style_.Control(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, ResultStatus);
        self->style_.Button(L"全选", SelectAll);
        self->style_.Button(L"关闭", IDCANCEL);
        self->style_.Button(L"复制全部", CopyAllButton);
        for (const auto id : {ResultText, SelectAll, static_cast<UINT>(IDCANCEL), CopyAllButton}) {
            if (const auto control = GetDlgItem(window, id)) {
                SetWindowSubclass(control, ResultShortcutProc, 1, reinterpret_cast<DWORD_PTR>(self));
            }
        }
        self->Layout(window);
        return 0;
    case WM_GETMINMAXINFO:
        self->style_.SetMinimumSize(*reinterpret_cast<MINMAXINFO*>(lParam), {330, 200});
        return 0;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) self->Layout(window);
        return 0;
    case WM_DPICHANGED:
        self->style_.ApplyDpi(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        self->Layout(window);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case SelectAll:
            if (!self->resultText_.empty()) {
                SetFocus(self->text_);
                SendMessageW(self->text_, EM_SETSEL, 0, -1);
            }
            return 0;
        case CopyAllButton:
        case IDOK:
            self->CopyAll();
            return 0;
        case IDCANCEL:
            SendMessageW(window, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    case WM_CLOSE: {
        auto closed = std::move(self->closed_);
        DestroyWindow(window);
        if (closed) closed();
        return 0;
    }
    case WM_NCDESTROY:
        self->closed_ = {};
        self->text_ = nullptr;
        self->window_ = nullptr;
        self->resultText_.clear();
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
