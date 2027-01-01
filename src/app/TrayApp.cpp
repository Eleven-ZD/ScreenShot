#include "app/TrayApp.h"

#include "app/CaptureSession.h"
#include "ui/ContextMenu.h"
#include "ui/SettingsWindow.h"
#include "ui/ToolbarIcons.h"

#include <commctrl.h>
#include <dwmapi.h>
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
constexpr UINT CancelLiveCommand = 113;
constexpr UINT LastRegionCommand = 114;
constexpr UINT CancelDelayCommand = 115;
constexpr UINT DelayCommand = 116;
constexpr UINT CopySavedImagePathCommand = 120;
constexpr UINT OpenSavedImageFolderCommand = 121;
constexpr UINT RegionCopyCommand = 122;
constexpr UINT TogglePinsVisibleCommand = 123;
constexpr UINT CloseAllPinsCommand = 124;
constexpr UINT FirstPinItem = 1000;
constexpr UINT_PTR CaptureDelayTimer = 0x4354;
constexpr wchar_t TrayClass[] = L"ScreenshotTool.Tray";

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

    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_HOTKEY_CLASS | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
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
        [this] { return settings_; },
        [this](bool enabled) {
            auto requested = settings_;
            requested.copyRecognizedTextDirectly = enabled;
            if (FAILED(SaveSettings(settingsPath_, requested))) return false;
            settings_ = std::move(requested);
            if (settingsWindow_) settingsWindow_->SyncRecognitionCopy(enabled);
            return true;
        },
        [this](std::optional<CaptureAppearance> appearance) {
            auto requested = settings_;
            requested.captureAppearance = appearance;
            if (FAILED(SaveSettings(settingsPath_, requested))) return false;
            settings_ = std::move(requested);
            if (settingsWindow_) settingsWindow_->SyncCaptureAppearance(appearance);
            return true;
        });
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
        if (!DispatchAppWindowKey(message)) {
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

void TrayApp::ShowMenu(PointPx anchor, bool keyboard) {
    if (stopping_) return;
    ContextMenuItem delay{0, L"延时区域截图", {}, true, false, ToolbarGlyph::Clock};
    delay.children = {{DelayCommand, L"立即"}, {DelayCommand + 1, L"3 秒"}, {DelayCommand + 2, L"5 秒"},
                      {DelayCommand + 3, L"10 秒"}};
    const auto currentPins = capture_ ? capture_->CurrentPins() : std::vector<CaptureSession::PinListing>{};
    const auto pins = currentPins.size();
    ContextMenuItem current{0, L"当前贴图"};
    for (size_t i = 0; i < currentPins.size() && i < 0xffffu - FirstPinItem; ++i) {
        const auto& pin = currentPins[i];
        auto label = L"贴图 " + std::to_wstring(i + 1) + L" · " + std::to_wstring(pin.size.x) +
                     L" × " + std::to_wstring(pin.size.y);
        if (!pin.visible) label += L"（隐藏）";
        current.children.emplace_back(FirstPinItem + static_cast<UINT>(i), std::move(label));
    }
    if (current.children.empty()) current.children.emplace_back(0, L"暂无贴图", L"", false);
    ContextMenuItem pinMenu{0, L"贴图 · " + std::to_wstring(pins) + L" 张", {}, true, false, ToolbarIcon(EditorAction::Pin)};
    pinMenu.children = {
        {PastePinCommand, L"粘贴为贴图"},
        {RestorePinCommand, L"恢复最近贴图", {}, capture_ && capture_->HasRestorablePin()},
        {},
        {TogglePinsVisibleCommand, capture_ && capture_->AnyPinVisible() ? L"隐藏所有贴图" : L"显示所有贴图", {}, pins != 0},
        {ExitPassthroughCommand, L"退出贴图穿透", {}, pins != 0},
        {CloseAllPinsCommand, L"关闭全部贴图…", {}, pins != 0}
    };
    pinMenu.children.push_back(std::move(current));
    std::vector<ContextMenuItem> items{
        {RegionCommand, L"区域截图", hotkeyId_ ? ShortcutLabel(settings_.captureHotkey) : L"", true, false, ToolbarGlyph::Square},
        {RegionCopyCommand, L"截图并复制", {}, true, false, ToolbarGlyph::Copy},
        {WindowCommand, L"截取活动窗口", {}, true, false, ToolbarGlyph::Layers},
        {DesktopCommand, L"截取所有显示器", {}, true, false, ToolbarGlyph::Monitor},
        {LastRegionCommand, L"重拍上次区域", {}, capture_ && capture_->HasLastRegion(), false, ToolbarIcon(EditorAction::Reselect)},
        std::move(delay),
        {},
        std::move(pinMenu)
    };
    if (pendingCapture_) items.insert(items.begin(), ContextMenuItem{CancelDelayCommand, L"取消延时截图"});
    if (capture_ && (capture_->IsStreaming() || capture_->HasLongCapture())) {
        items.emplace_back();
        if (capture_->IsStreaming()) {
            const bool canFinish = capture_->CanControlLive();
            items.emplace_back(FinishLiveCommand, capture_->ReadyToRecord() ? L"开始录屏" : L"完成连续采集", L"", canFinish);
            items.emplace_back(CancelLiveCommand, L"取消采集并返回编辑", L"", canFinish);
        }
        if (capture_->HasLongCapture()) items.emplace_back(SaveLongCommand, L"保存超长截图");
    }
    if (capture_ && capture_->HasLastSavedImage()) {
        items.emplace_back();
        ContextMenuItem saved{0, L"最近保存的截图"};
        saved.children = {{CopySavedImagePathCommand, L"复制文件路径"}, {OpenSavedImageFolderCommand, L"打开所在文件夹"}};
        items.push_back(std::move(saved));
    }
    items.emplace_back();
    items.emplace_back(SettingsCommand, L"设置", L"", true, false, ToolbarGlyph::Settings);
    items.emplace_back(QuitCommand, L"退出", L"", true, false, ToolbarGlyph::Power);

    NOTIFYICONIDENTIFIER icon{sizeof(icon), window_, IconId, {}};
    RECT bounds{};
    ContextMenuPlacement placement{TPM_BOTTOMALIGN | TPM_VERTICAL, std::nullopt, true};
    if (SUCCEEDED(Shell_NotifyIconGetRect(&icon, &bounds))) {
        placement.exclude = RectPx{bounds.left, bounds.top, bounds.right, bounds.bottom};
        if (keyboard || !placement.exclude->Contains(anchor)) {
            anchor = {bounds.left + (bounds.right - bounds.left) / 2, bounds.top};
        }
    } else if (keyboard || anchor == PointPx{-1, -1}) {
        POINT cursor{};
        GetCursorPos(&cursor);
        anchor = {cursor.x, cursor.y};
    }
    const HWND owner = window_;
    SetForegroundWindow(owner);
    showingMenu_ = true;
    const auto command = ShowContextMenu(owner, anchor, items, placement);
    showingMenu_ = false;
    if (stopping_ || !IsWindow(owner)) return;
    PostMessageW(owner, WM_NULL, 0, 0);
    if (capture_ && command >= FirstPinItem && command - FirstPinItem < currentPins.size()) {
        capture_->RevealPin(currentPins[command - FirstPinItem].pin);
    } else if (command) {
        SendMessageW(owner, WM_COMMAND, MAKEWPARAM(command, 0), 0);
    } else {
        Shell_NotifyIconW(NIM_SETFOCUS, &trayIcon_);
    }
    if (pendingCapture_ && GetTickCount64() >= captureDeadline_) PostMessageW(owner, WM_TIMER, CaptureDelayTimer, 0);
}

void TrayApp::ShowSettings() {
    if (!settingsWindow_) {
        settingsWindow_ = std::make_unique<SettingsWindow>(instance_, window_,
            [this](Settings requested) { return ApplySettings(std::move(requested)); });
    }
    settingsWindow_->Show(settings_, hotkeyId_ != 0);
}

// Commit configuration before releasing the previous hotkey registration.
SettingsSaveResult TrayApp::ApplySettings(Settings requested) {
    const bool changeRegistration = !hotkeyId_ || requested.captureHotkey != settings_.captureHotkey;
    const int newId = hotkeyId_ == 1 ? 2 : 1;
    if (changeRegistration && !RegisterHotKey(window_, newId,
            requested.captureHotkey.modifiers | MOD_NOREPEAT, requested.captureHotkey.virtualKey)) {
        return SettingsSaveResult::HotkeyUnavailable;
    }
    const HRESULT saved = SaveSettings(settingsPath_, requested);
    if (FAILED(saved)) {
        if (changeRegistration) {
            UnregisterHotKey(window_, newId);
        }
        return SettingsSaveResult::WriteFailed;
    }
    if (changeRegistration) {
        if (hotkeyId_) {
            UnregisterHotKey(window_, hotkeyId_);
        }
        hotkeyId_ = newId;
    }
    const bool pinBorderChanged = settings_.pinBorder != requested.pinBorder;
    settings_ = std::move(requested);
    if (capture_ && pinBorderChanged) capture_->SetPinBorder(settings_.pinBorder);
    return SettingsSaveResult::Saved;
}

/// Schedule the capture without reading the desktop until the deadline.
void TrayApp::StartCapture(CaptureCommand command, std::optional<CaptureDelay> oneTime) {
    if (stopping_ || !capture_ || !capture_->CanStart()) return;
    CancelCaptureDelay();
    const auto seconds = CaptureDelaySeconds(oneTime.value_or(settings_.captureDelay));
    if (!seconds) {
        CaptureNow(command);
        return;
    }
    if (!SetTimer(window_, CaptureDelayTimer, seconds * 1000, nullptr)) {
        Notify(L"无法设置截图倒计时，请重试。");
        return;
    }
    pendingCapture_ = command;
    captureDeadline_ = GetTickCount64() + seconds * 1000;
    UpdateTrayTip();
}

void TrayApp::CancelCaptureDelay() {
    if (!pendingCapture_) return;
    KillTimer(window_, CaptureDelayTimer);
    pendingCapture_.reset();
    UpdateTrayTip();
}

void TrayApp::FinishCaptureDelay() {
    if (showingMenu_ || !pendingCapture_ || GetTickCount64() < captureDeadline_) return;
    const auto command = *pendingCapture_;
    CancelCaptureDelay();
    if (capture_ && capture_->CanStart()) CaptureNow(command);
    else Notify(L"当前编辑或采集尚未结束，延时截图已取消。");
}

void TrayApp::UpdateTrayTip() {
    wcscpy_s(trayIcon_.szTip, pendingCapture_ ? L"截图工具 · 等待延时截图，可右键取消" : L"截图工具");
    auto icon = trayIcon_;
    icon.uFlags = NIF_TIP | NIF_SHOWTIP;
    Shell_NotifyIconW(NIM_MODIFY, &icon);
}

/// Resolve the target window when the new capture actually starts.
void TrayApp::CaptureNow(CaptureCommand command) {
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
    CancelCaptureDelay();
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
            ShowMenu({GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)}, LOWORD(lParam) == NIN_KEYSELECT);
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
            if (!settingsWindow_ || !settingsWindow_->CapturingHotkey()) StartCapture(CaptureCommand::Region);
        }
        return 0;
    case WM_TIMER:
        if (wParam == CaptureDelayTimer) {
            FinishCaptureDelay();
            return 0;
        }
        if (capture_) {
            capture_->OnTimer(wParam);
        }
        return 0;
    case WM_DISPLAYCHANGE:
        CancelCaptureDelay();
        if (capture_) {
            capture_->OnTopologyChanged();
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case RegionCommand: StartCapture(CaptureCommand::Region); break;
        case RegionCopyCommand: StartCapture(CaptureCommand::RegionCopy); break;
        case WindowCommand: StartCapture(CaptureCommand::ActiveWindow); break;
        case DesktopCommand: StartCapture(CaptureCommand::AllDisplays); break;
        case LastRegionCommand: StartCapture(CaptureCommand::LastRegion); break;
        case CancelDelayCommand: CancelCaptureDelay(); break;
        case DelayCommand: case DelayCommand + 1: case DelayCommand + 2: case DelayCommand + 3:
            StartCapture(CaptureCommand::Region, static_cast<CaptureDelay>(LOWORD(wParam) - DelayCommand));
            break;
        case PastePinCommand: if (capture_) capture_->PastePin(); break;
        case RestorePinCommand: if (capture_) capture_->RestorePin(); break;
        case ExitPassthroughCommand: if (capture_) capture_->ExitPinPassthrough(); break;
        case TogglePinsVisibleCommand: if (capture_) capture_->TogglePinsVisible(); break;
        case CloseAllPinsCommand: if (capture_) capture_->CloseAllPins(); break;
        case FinishLiveCommand: if (capture_) capture_->FinishLive(); break;
        case CancelLiveCommand: if (capture_) capture_->CancelLive(); break;
        case SaveLongCommand: if (capture_) capture_->SaveLongCapture(); break;
        case CopySavedImagePathCommand: if (capture_) capture_->CopyLastSavedPath(); break;
        case OpenSavedImageFolderCommand: if (capture_) capture_->OpenLastSavedFolder(); break;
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

}
