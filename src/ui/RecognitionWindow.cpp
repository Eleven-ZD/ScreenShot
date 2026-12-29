#include "ui/RecognitionWindow.h"
#include "io/ClipboardImage.h"

#include <algorithm>

namespace screenshot {
namespace {
constexpr wchar_t ClassName[] = L"ScreenshotTool.Recognition";
}

RecognitionWindow::~RecognitionWindow() { if (window_) DestroyWindow(window_); }

void RecognitionWindow::Show(const RecognitionResult& result) {
    if (!window_) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Proc;
        cls.hInstance = instance_;
        cls.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        cls.lpszClassName = ClassName;
        RegisterClassW(&cls);
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, ClassName, L"识别结果",
            WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 520, 385, owner_, nullptr, instance_, this);
    }
    if (!window_) return;
    SetWindowTextW(window_, result.kind == RecognitionKind::Qr ? L"二维码识别" : L"文字识别");
    SetWindowTextW(text_, result.text.empty() ? L"没有识别到内容。" : result.text.c_str());
    ShowWindow(window_, SW_SHOW);
    SetForegroundWindow(window_);
    SetFocus(text_);
}

LRESULT CALLBACK RecognitionWindow::Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<RecognitionWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_CREATE:
        self->text_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
            WS_VSCROLL | ES_LEFT | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            8, 8, 470, 250, window, nullptr, self->instance_, nullptr);
        CreateWindowW(L"BUTTON", L"复制全部", WS_CHILD | WS_VISIBLE, 8, 270, 100, 28, window,
                      reinterpret_cast<HMENU>(1), self->instance_, nullptr);
        SendMessageW(self->text_, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        return 0;
    case WM_SIZE: {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        MoveWindow(self->text_, 8, 8, std::max(1, width - 16), std::max(1, height - 54), TRUE);
        MoveWindow(GetDlgItem(window, 1), 8, std::max(8, height - 39), 100, 28, TRUE);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == 1) {
            std::wstring value(static_cast<size_t>(GetWindowTextLengthW(self->text_)) + 1, L'\0');
            value.resize(GetWindowTextW(self->text_, value.data(), static_cast<int>(value.size())));
            if (FAILED(TryWriteClipboardText(window, value))) MessageBoxW(window, L"剪贴板正在使用。", L"识别", MB_ICONWARNING);
        }
        return 0;
    case WM_NCDESTROY:
        self->text_ = nullptr;
        self->window_ = nullptr;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
