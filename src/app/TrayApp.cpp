#include "app/TrayApp.h"

#include "app/CaptureSession.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <winrt/base.h>

#include <utility>

namespace screenshot {
namespace {

constexpr UINT TrayMessage = WM_APP + 1;
constexpr UINT UiDispatchMessage = WM_APP + 2;
constexpr UINT IconId = 1;
constexpr UINT RegionCommand = 101;
constexpr UINT WindowCommand = 102;
constexpr UINT DesktopCommand = 103;
constexpr UINT PastePinCommand = 104;
constexpr UINT SettingsCommand = 105;
constexpr UINT RestorePinCommand = 107;
constexpr UINT ExitPassthroughCommand = 108;
constexpr UINT FinishLiveCommand = 109;
constexpr UINT SaveLongCommand = 112;
constexpr UINT QuitCommand = 106;
constexpr UINT SaveSettingsCommand = 110;
constexpr UINT BrowseFolderCommand = 111;
constexpr wchar_t TrayClass[] = L"ScreenshotTool.Tray";
constexpr wchar_t SettingsClass[] = L"ScreenshotTool.Settings";

std::wstring ControlText(HWND control) {
    const int length = GetWindowTextLengthW(control);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    text.resize(static_cast<size_t>(GetWindowTextW(control, text.data(), length + 1)));
    return text;
}

UINT FromControlModifiers(BYTE flags) noexcept {
    return ((flags & HOTKEYF_CONTROL) ? MOD_CONTROL : 0u) |
           ((flags & HOTKEYF_ALT) ? MOD_ALT : 0u) |
           ((flags & HOTKEYF_SHIFT) ? MOD_SHIFT : 0u);
}

BYTE ToControlModifiers(UINT flags) noexcept {
    return static_cast<BYTE>(((flags & MOD_CONTROL) ? HOTKEYF_CONTROL : 0) |
                             ((flags & MOD_ALT) ? HOTKEYF_ALT : 0) |
                             ((flags & MOD_SHIFT) ? HOTKEYF_SHIFT : 0));
}

}

TrayApp::TrayApp() = default;

TrayApp::~TrayApp() {
    capture_.reset();
    if (instanceLock_) {
        CloseHandle(instanceLock_);
    }
}

int TrayApp::Run(HINSTANCE instance, bool portable, bool measure) {
    instance_ = instance;
    instanceLock_ = CreateMutexW(nullptr, FALSE, L"Local\\ScreenshotTool.SingleInstance");
    if (!instanceLock_) {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(nullptr, L"截图工具已在系统托盘运行。", L"截图工具", MB_ICONINFORMATION);
        return 0;
    }

    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_HOTKEY_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    lastForeground_ = GetForegroundWindow();
    settingsPath_ = ResolveSettingsPath(portable);
    settings_ = LoadSettings(settingsPath_);

    WNDCLASSW trayClass{};
    trayClass.lpfnWndProc = WindowProc;
    trayClass.hInstance = instance_;
    trayClass.lpszClassName = TrayClass;
    if (!RegisterClassW(&trayClass)) {
        return 1;
    }

    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, TrayClass, L"截图工具", WS_POPUP,
                              0, 0, 0, 0, nullptr, nullptr, instance_, this);
    if (!window_) {
        return 1;
    }
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                     ForegroundChanged, 0, 0,
                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    capture_ = std::make_unique<CaptureSession>(
        instance_, window_, measure,
        [this](std::function<void()> action) { return Post(std::move(action)); },
        [this](const std::wstring& message) { Notify(message); },
        [this] { return settings_.saveDirectory; });
    AddTrayIcon();
    if (RegisterHotKey(window_, 1, settings_.captureHotkey.modifiers | MOD_NOREPEAT,
                       settings_.captureHotkey.virtualKey)) {
        hotkeyId_ = 1;
    } else {
        Notify(L"截图快捷键已被占用。可以在托盘设置中更改。");
    }

    MSG message{};
    BOOL result{};
    while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
        if (!settingsWindow_ || !IsDialogMessageW(settingsWindow_, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return result == -1 ? 1 : static_cast<int>(message.wParam);
}

void TrayApp::AddTrayIcon() {
    if (!trayIcon_.cbSize) {
        trayIcon_.cbSize = sizeof(trayIcon_);
        trayIcon_.hWnd = window_;
        trayIcon_.uID = IconId;
        trayIcon_.uCallbackMessage = TrayMessage;
        trayIcon_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(trayIcon_.szTip, L"截图工具");
    }
    trayIcon_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    if (Shell_NotifyIconW(NIM_ADD, &trayIcon_)) {
        trayIcon_.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &trayIcon_);
    }
}

void TrayApp::Notify(const std::wstring& message) {
    if (!window_ || stopping_) {
        return;
    }
    auto info = trayIcon_;
    info.uFlags = NIF_INFO;
    info.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(info.szInfoTitle, L"截图工具", _TRUNCATE);
    wcsncpy_s(info.szInfo, message.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &info);
}

bool TrayApp::Post(std::function<void()> action) {
    const std::scoped_lock lock(dispatchMutex_);
    if (stopping_) {
        return false;
    }
    dispatch_.push_back(std::move(action));
    if (PostMessageW(window_, UiDispatchMessage, 0, 0)) {
        return true;
    }
    dispatch_.pop_back();
    return false;
}

void TrayApp::ShowMenu() {
    const HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }
    AppendMenuW(menu, MF_STRING, RegionCommand, L"区域截图");
    AppendMenuW(menu, MF_STRING, WindowCommand, L"截取活动窗口");
    AppendMenuW(menu, MF_STRING, DesktopCommand, L"截取所有显示器");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, PastePinCommand, L"粘贴为贴图");
    AppendMenuW(menu, MF_STRING, RestorePinCommand, L"恢复最近贴图");
    AppendMenuW(menu, MF_STRING, ExitPassthroughCommand, L"退出贴图穿透");
    if (capture_ && capture_->IsStreaming()) AppendMenuW(menu, MF_STRING, FinishLiveCommand, L"结束连续采集");
    if (capture_ && capture_->HasLongCapture()) AppendMenuW(menu, MF_STRING, SaveLongCommand, L"保存超长截图");
    AppendMenuW(menu, MF_STRING, SettingsCommand, L"设置");
    AppendMenuW(menu, MF_STRING, QuitCommand, L"退出");
    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(window_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, cursor.x, cursor.y, 0, window_, nullptr);
    PostMessageW(window_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void TrayApp::ShowSettings() {
    if (settingsWindow_) {
        SetForegroundWindow(settingsWindow_);
        return;
    }
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = SettingsProc;
    windowClass.hInstance = instance_;
    windowClass.lpszClassName = SettingsClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    RegisterClassW(&windowClass);
    const UINT dpi = GetDpiForSystem();
    RECT bounds{0, 0, MulDiv(480, dpi, 96), MulDiv(165, dpi, 96)};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectExForDpi(&bounds, style, FALSE, WS_EX_TOOLWINDOW, dpi);
    settingsWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW, SettingsClass, L"截图工具设置", style,
                                      CW_USEDEFAULT, CW_USEDEFAULT, bounds.right - bounds.left,
                                      bounds.bottom - bounds.top, window_, nullptr, instance_, this);
    if (settingsWindow_) {
        ShowWindow(settingsWindow_, SW_SHOW);
        SetForegroundWindow(settingsWindow_);
        SetFocus(hotkeyInput_);
    }
}

// Commit configuration before releasing the previous hotkey registration.
HRESULT TrayApp::ApplySettings(Settings requested) {
    const bool changeRegistration = !hotkeyId_ || requested.captureHotkey != settings_.captureHotkey;
    const int newId = hotkeyId_ == 1 ? 2 : 1;
    if (changeRegistration && !RegisterHotKey(window_, newId,
            requested.captureHotkey.modifiers | MOD_NOREPEAT, requested.captureHotkey.virtualKey)) {
        return LastErrorResult();
    }
    const HRESULT saved = SaveSettings(settingsPath_, requested);
    if (FAILED(saved)) {
        if (changeRegistration) {
            UnregisterHotKey(window_, newId);
        }
        return saved;
    }
    if (changeRegistration) {
        if (hotkeyId_) {
            UnregisterHotKey(window_, hotkeyId_);
        }
        hotkeyId_ = newId;
    }
    settings_ = std::move(requested);
    return S_OK;
}

void TrayApp::StartCapture(CaptureCommand command) {
    if (stopping_ || !capture_) {
        return;
    }
    const HWND foreground = GetForegroundWindow();
    DWORD process{};
    GetWindowThreadProcessId(foreground, &process);
    if (foreground && process != GetCurrentProcessId() && !IsIconic(foreground)) {
        wchar_t name[64]{};
        GetClassNameW(foreground, name, static_cast<int>(std::size(name)));
        if (std::wstring_view(name) != L"Shell_TrayWnd") {
            lastForeground_ = foreground;
        }
    }
    capture_->Start(command, lastForeground_);
}

void TrayApp::Stop() {
    {
        const std::scoped_lock lock(dispatchMutex_);
        if (stopping_) {
            return;
        }
        stopping_ = true;
        dispatch_.clear();
    }
    // Keep the session alive until any nested dialog and the main loop return.
    if (capture_) {
        capture_->Cancel();
    }
    if (foregroundHook_) {
        UnhookWinEvent(foregroundHook_);
    }
    if (hotkeyId_) {
        UnregisterHotKey(window_, hotkeyId_);
    }
    Shell_NotifyIconW(NIM_DELETE, &trayIcon_);
    DestroyWindow(window_);
}

LRESULT CALLBACK TrayApp::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* app = static_cast<TrayApp*>(create->lpCreateParams);
        app->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    const auto app = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return app ? app->HandleMessage(message, wParam, lParam) : DefWindowProcW(window, message, wParam, lParam);
}

void CALLBACK TrayApp::ForegroundChanged(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) {
    if (!window || object != OBJID_WINDOW || IsIconic(window)) {
        return;
    }
    wchar_t name[64]{};
    GetClassNameW(window, name, static_cast<int>(std::size(name)));
    if (std::wstring_view(name) == L"Shell_TrayWnd" || std::wstring_view(name) == L"Shell_SecondaryTrayWnd") {
        return;
    }
    const auto owner = FindWindowW(TrayClass, nullptr);
    const auto app = owner ? reinterpret_cast<TrayApp*>(GetWindowLongPtrW(owner, GWLP_USERDATA)) : nullptr;
    if (app) {
        app->lastForeground_ = window;
    }
}

LRESULT TrayApp::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    if (taskbarCreated_ && message == taskbarCreated_) {
        AddTrayIcon();
        return 0;
    }
    switch (message) {
    case TrayMessage:
        if (LOWORD(lParam) == WM_CONTEXTMENU || LOWORD(lParam) == NIN_KEYSELECT) {
            ShowMenu();
        } else if (LOWORD(lParam) == NIN_SELECT) {
            StartCapture(CaptureCommand::Region);
        }
        return 0;
    case UiDispatchMessage: {
        std::deque<std::function<void()>> pending;
        {
            const std::scoped_lock lock(dispatchMutex_);
            pending.swap(dispatch_);
        }
        for (auto& action : pending) {
            if (stopping_) {
                break;
            }
            action();
        }
        return 0;
    }
    case WM_HOTKEY:
        if (hotkeyId_ && wParam == static_cast<WPARAM>(hotkeyId_)) {
            StartCapture(CaptureCommand::Region);
        }
        return 0;
    case WM_TIMER:
        if (capture_) {
            capture_->OnTimer(wParam);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (capture_) {
            capture_->OnTopologyChanged();
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case RegionCommand: StartCapture(CaptureCommand::Region); break;
        case WindowCommand: StartCapture(CaptureCommand::ActiveWindow); break;
        case DesktopCommand: StartCapture(CaptureCommand::AllDisplays); break;
        case PastePinCommand: if (capture_) capture_->PastePin(); break;
        case RestorePinCommand: if (capture_) capture_->RestorePin(); break;
        case ExitPassthroughCommand: if (capture_) capture_->ExitPinPassthrough(); break;
        case FinishLiveCommand: if (capture_) capture_->FinishLive(); break;
        case SaveLongCommand: if (capture_) capture_->SaveLongCapture(); break;
        case SettingsCommand: ShowSettings(); break;
        case QuitCommand: Stop(); break;
        }
        return 0;
    case WM_CLOSE:
        Stop();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window_, message, wParam, lParam);
    }
}

LRESULT CALLBACK TrayApp::SettingsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto app = reinterpret_cast<TrayApp*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    return app ? app->HandleSettingsMessage(window, message, wParam, lParam)
               : DefWindowProcW(window, message, wParam, lParam);
}

LRESULT TrayApp::HandleSettingsMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_CREATE: {
        const UINT dpi = GetDpiForWindow(window);
        const auto child = [&](const wchar_t* type, const wchar_t* text, DWORD style,
                               int x, int y, int width, int height, UINT id = 0) {
            const auto dip = [dpi](int value) { return MulDiv(value, dpi, 96); };
            HWND control = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
                dip(x), dip(y), dip(width), dip(height), window,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), instance_, nullptr);
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            return control;
        };
        child(L"STATIC", L"截图快捷键", 0, 16, 20, 105, 22);
        hotkeyInput_ = child(HOTKEY_CLASSW, L"", WS_TABSTOP | WS_BORDER, 125, 16, 205, 25);
        SendMessageW(hotkeyInput_, HKM_SETHOTKEY,
                     MAKEWORD(settings_.captureHotkey.virtualKey, ToControlModifiers(settings_.captureHotkey.modifiers)), 0);
        child(L"STATIC", L"快速保存目录", 0, 16, 59, 105, 22);
        folderInput_ = child(L"EDIT", settings_.saveDirectory.c_str(), WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
                             125, 54, 245, 26);
        child(L"BUTTON", L"浏览", WS_TABSTOP, 380, 54, 78, 26, BrowseFolderCommand);
        child(L"BUTTON", L"保存", WS_TABSTOP | BS_DEFPUSHBUTTON, 365, 112, 93, 30, SaveSettingsCommand);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == BrowseFolderCommand) {
            winrt::com_ptr<IFileOpenDialog> dialog;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(dialog.put())))) {
                dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
                winrt::com_ptr<IShellItem> result;
                PWSTR path{};
                if (SUCCEEDED(dialog->Show(window)) && SUCCEEDED(dialog->GetResult(result.put())) &&
                    SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    SetWindowTextW(folderInput_, path);
                    CoTaskMemFree(path);
                }
            }
        }
        if (LOWORD(wParam) == SaveSettingsCommand || LOWORD(wParam) == IDOK) {
            const WORD raw = static_cast<WORD>(SendMessageW(hotkeyInput_, HKM_GETHOTKEY, 0, 0));
            const Hotkey shortcut{FromControlModifiers(HIBYTE(raw)), LOBYTE(raw)};
            const auto directory = std::filesystem::path(ControlText(folderInput_));
            if (!shortcut.modifiers || !shortcut.virtualKey || !directory.is_absolute()) {
                MessageBoxW(window, L"请选择带修饰键的快捷键，并填写完整保存路径。", L"设置", MB_ICONWARNING);
            } else if (SUCCEEDED(ApplySettings({shortcut, directory}))) {
                DestroyWindow(window);
            } else {
                MessageBoxW(window, L"设置保存失败。请检查快捷键是否被占用、设置目录是否可写。", L"设置", MB_ICONWARNING);
            }
        }
        if (LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(window);
        }
        return 0;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_NCDESTROY:
        settingsWindow_ = nullptr;
        hotkeyInput_ = nullptr;
        folderInput_ = nullptr;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
