#include "ui/RecordingPreview.h"

#include <shellapi.h>
#include <shobjidl.h>

namespace screenshot {
namespace {
constexpr wchar_t PreviewClass[] = L"ScreenshotTool.RecordingPreview";
constexpr UINT ExportResult = WM_APP + 7;

std::optional<std::pair<std::filesystem::path, bool>> ExportPath(HWND window, unsigned mode) {
    const wchar_t* extensions[] = {L"mp4", L"gif", L"webp"};
    winrt::com_ptr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.put())))) return {};
    const auto extension = extensions[mode];
    const auto pattern = std::wstring(L"*.") + extension;
    const COMDLG_FILTERSPEC type{extension, pattern.c_str()};
    dialog->SetFileTypes(1, &type);
    dialog->SetDefaultExtension(extension);
    dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetFileName(L"Recording");
    if (FAILED(dialog->Show(window))) return {};
    winrt::com_ptr<IShellItem> item;
    PWSTR path{};
    if (FAILED(dialog->GetResult(item.put())) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(path, CoTaskMemFree);
    std::filesystem::path result(path);
    result.replace_extension(std::wstring(L".") + extension);
    const bool exists = GetFileAttributesW(result.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (exists && MessageBoxW(window, L"替换已存在的文件？", L"导出", MB_YESNO | MB_DEFBUTTON2) != IDYES) return {};
    return std::pair{result, exists};
}

}

RecordingPreview::~RecordingPreview() {
    worker_.request_stop();
    if (worker_.joinable()) worker_.join();
    if (window_) DestroyWindow(window_);
}

void RecordingPreview::Show(RecordingArtifact artifact) {
    if (exporting_) {
        worker_.request_stop();
        if (worker_.joinable()) worker_.join();
        exporting_ = false;
    }
    artifact_ = std::move(artifact);
    if (!window_) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Proc;
        cls.hInstance = instance_;
        cls.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        cls.lpszClassName = PreviewClass;
        RegisterClassW(&cls);
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, PreviewClass, L"录屏预览",
                                  WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, 465, 158,
                                  owner_, nullptr, instance_, this);
    }
    if (!window_) return;
    std::wstring status = L"录制时长 " + std::to_wstring(artifact_->duration / 10000000) + L" 秒";
    status += artifact_->hardware ? L" · 硬件编码" : L" · 软件编码";
    if (artifact_->incomplete) status += L" · 部分内容可能不完整";
    SetWindowTextW(GetDlgItem(window_, 6), status.c_str());
    ShowWindow(window_, SW_SHOW);
    SetForegroundWindow(window_);
}

void RecordingPreview::Export(unsigned mode) {
    if (!artifact_ || exporting_) return;
    const auto path = ExportPath(window_, mode);
    if (!path || !window_ || !artifact_) return;
    exporting_ = true;
    worker_ = std::jthread([target = window_, artifact = *artifact_, path = *path, mode](std::stop_token stop) {
        const auto init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT result = init;
        if (SUCCEEDED(init)) {
            try {
                result = mode == 0 ? SaveRecording(artifact, path.first, path.second) :
                    ExportAnimation(artifact, {mode == 1 ? AnimationFormat::Gif : AnimationFormat::WebP, 15, 1280},
                                    path.first, path.second, stop);
            } catch (...) { result = E_FAIL; }
            CoUninitialize();
        }
        if (!stop.stop_requested()) PostMessageW(target, ExportResult, static_cast<WPARAM>(result), 0);
    });
}

LRESULT CALLBACK RecordingPreview::Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<RecordingPreview*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_CREATE: {
        CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE, 14, 14, 420, 23,
                      window, reinterpret_cast<HMENU>(6), self->instance_, nullptr);
        const wchar_t* names[] = {L"播放预览", L"保存 MP4", L"导出 GIF", L"导出 WebP"};
        for (unsigned i = 0; i < 4; ++i) {
#ifndef SCREENSHOT_FULL
            if (i > 1) break;
#endif
            CreateWindowW(L"BUTTON", names[i], WS_CHILD | WS_VISIBLE | WS_TABSTOP, 12 + 110 * i, 52, 101, 30,
                          window, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(i + 1)), self->instance_, nullptr);
        }
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == 1 && self->artifact_) {
            if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", self->artifact_->Path().c_str(),
                                                       nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
                MessageBoxW(window, L"Windows 未找到可用的 MP4 播放器。", L"录屏预览", MB_ICONWARNING);
            }
        } else if (LOWORD(wParam) >= 2 && LOWORD(wParam) <= 4) self->Export(LOWORD(wParam) - 2);
        return 0;
    case ExportResult:
        self->exporting_ = false;
        MessageBoxW(window, SUCCEEDED(static_cast<HRESULT>(wParam)) ? L"已保存。" : L"导出失败，可重试。",
                    L"录屏预览", MB_OK);
        return 0;
    case WM_NCDESTROY:
        self->worker_.request_stop();
        if (self->worker_.joinable()) self->worker_.join();
        self->artifact_.reset();
        self->exporting_ = false;
        self->window_ = nullptr;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
