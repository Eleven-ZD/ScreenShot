#include "ui/LiveCaptureControls.h"

#include "graphics/ImageTypes.h"
#include <algorithm>

namespace screenshot {
namespace {
constexpr wchar_t ClassName[] = L"ScreenshotTool.LiveControl";
constexpr UINT CompleteId = 1, CancelId = 2, AutoId = 3, StartTrim = 4, EndTrim = 5;
}

LiveCaptureControls::~LiveCaptureControls() { Close(); }

HRESULT LiveCaptureControls::Show(LiveMode mode, const LiveCaptureRequest& request,
                                  bool autoAvailable, Action action) {
    Close();
    mode_ = mode;
    autoAvailable_ = autoAvailable;
    action_ = std::move(action);
    WNDCLASSW cls{};
    cls.lpfnWndProc = Proc;
    cls.hInstance = instance_;
    cls.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    cls.lpszClassName = ClassName;
    RegisterClassW(&cls);
    const int width = 372;
    const int height = mode == LiveMode::Scroll ? 380 : 132;
    const auto monitor = request.monitor.bounds;
    const auto region = request.region;
    const int x = std::clamp(region.right + 8, monitor.left, std::max(monitor.left, monitor.right - width));
    const int y = std::clamp(region.top, monitor.top, std::max(monitor.top, monitor.bottom - height));
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, ClassName,
                              mode == LiveMode::Scroll ? L"长截图" : L"录制中",
                              WS_CAPTION | WS_SYSMENU, x, y, width, height, owner_, nullptr, instance_, this);
    if (!window_) return LastErrorResult();
    if (!SetWindowDisplayAffinity(window_, WDA_EXCLUDEFROMCAPTURE)) {
        const RectPx alternatives[] = {
            {monitor.left, monitor.top, region.left, monitor.bottom},
            {region.right, monitor.top, monitor.right, monitor.bottom},
            {monitor.left, monitor.top, monitor.right, region.top},
            {monitor.left, region.bottom, monitor.right, monitor.bottom},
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
    SetWindowTextW(status_, text.c_str());
    if (preview && preview->Valid()) {
        preview_ = std::move(preview);
        InvalidateRect(window_, nullptr, TRUE);
    }
}

void LiveCaptureControls::Close() {
    if (window_) DestroyWindow(window_);
    preview_.reset();
}

LRESULT CALLBACK LiveCaptureControls::Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<LiveCaptureControls*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_CREATE: {
        const auto child = [&](LPCWSTR type, LPCWSTR label, DWORD style, int x, int y, int w, int h, UINT id) {
            return CreateWindowW(type, label, WS_CHILD | WS_VISIBLE | style, x, y, w, h,
                window, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), self->instance_, nullptr);
        };
        self->status_ = child(L"STATIC", L"正在取得画面…", 0, 10, 10, 350, 25, 0);
        child(L"BUTTON", L"完成", WS_TABSTOP, 10, 40, 69, 25, CompleteId);
        child(L"BUTTON", L"取消", WS_TABSTOP, 88, 40, 69, 25, CancelId);
        if (self->mode_ == LiveMode::Scroll) {
            if (self->autoAvailable_) child(L"BUTTON", L"自动滚动", WS_TABSTOP, 165, 40, 100, 25, AutoId);
            child(L"STATIC", L"裁开头", 0, 10, 82, 55, 25, 0);
            child(L"EDIT", L"0", WS_BORDER | ES_NUMBER, 67, 80, 60, 24, StartTrim);
            child(L"STATIC", L"裁末尾", 0, 145, 82, 55, 25, 0);
            child(L"EDIT", L"0", WS_BORDER | ES_NUMBER, 203, 80, 60, 24, EndTrim);
        }
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == CompleteId) self->action_(LiveControl::Complete,
            static_cast<int>(GetDlgItemInt(window, StartTrim, nullptr, FALSE)),
            static_cast<int>(GetDlgItemInt(window, EndTrim, nullptr, FALSE)));
        if (LOWORD(wParam) == CancelId) self->action_(LiveControl::Cancel, 0, 0);
        if (LOWORD(wParam) == AutoId) self->action_(LiveControl::ToggleAuto, 0, 0);
        return 0;
    case WM_CLOSE:
        self->action_(LiveControl::Cancel, 0, 0);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        if (self->preview_) {
            const auto& image = *self->preview_;
            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = image.width;
            info.bmiHeader.biHeight = -image.height;
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            StretchDIBits(dc, 10, 110, image.width, image.height, 0, 0, image.width, image.height,
                image.bytes.data(), &info, DIB_RGB_COLORS, SRCCOPY);
        }
        EndPaint(window, &paint);
        return 0;
    }
    case WM_NCDESTROY:
        self->window_ = nullptr;
        self->status_ = nullptr;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
