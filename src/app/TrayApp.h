#pragma once

#include "app/Settings.h"


#include <shellapi.h>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>

namespace screenshot {

struct PointPx;
class CaptureSession;
class SettingsWindow;
enum class CaptureCommand;

class TrayApp {
public:
    TrayApp();
    ~TrayApp();

    int Run(HINSTANCE instance, bool portable, bool measure);

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static void CALLBACK ForegroundChanged(HWINEVENTHOOK hook, DWORD event, HWND window,
                                           LONG object, LONG child, DWORD thread, DWORD time);

    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    bool Post(std::function<void()> action);
    void AddTrayIcon();
    void ShowMenu(PointPx anchor, bool keyboard);
    void ShowSettings();
    void Notify(const std::wstring& message);
    void StartCapture(CaptureCommand command, std::optional<CaptureDelay> oneTime = std::nullopt);
    void CaptureNow(CaptureCommand command);
    void CancelCaptureDelay();
    void FinishCaptureDelay();
    void UpdateTrayTip();
    void Stop();
    SettingsSaveResult ApplySettings(Settings requested);

    HINSTANCE instance_{};
    HWND window_{};
    std::unique_ptr<SettingsWindow> settingsWindow_;
    HWND lastForeground_{};
    HWINEVENTHOOK foregroundHook_{};
    HANDLE instanceLock_{};
    UINT taskbarCreated_{};
    int hotkeyId_{};
    NOTIFYICONDATAW trayIcon_{};
    std::filesystem::path settingsPath_;
    Settings settings_;
    std::unique_ptr<CaptureSession> capture_;
    std::mutex dispatchMutex_;
    std::deque<std::function<void()>> dispatch_;
    bool stopping_{};
    bool showingMenu_{};
    std::optional<CaptureCommand> pendingCapture_;
    ULONGLONG captureDeadline_{};
};

}
