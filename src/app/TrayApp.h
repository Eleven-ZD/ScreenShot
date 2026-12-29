#pragma once

#include "app/Settings.h"

#include <shellapi.h>

#include <deque>
#include <functional>
#include <memory>
#include <mutex>

namespace screenshot {

class CaptureSession;
enum class CaptureCommand;

class TrayApp {
public:
    TrayApp();
    ~TrayApp();

    int Run(HINSTANCE instance, bool portable, bool measure);

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SettingsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static void CALLBACK ForegroundChanged(HWINEVENTHOOK hook, DWORD event, HWND window,
                                           LONG object, LONG child, DWORD thread, DWORD time);

    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleSettingsMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    bool Post(std::function<void()> action);
    void AddTrayIcon();
    void ShowMenu();
    void ShowSettings();
    void Notify(const std::wstring& message);
    void StartCapture(CaptureCommand command);
    void Stop();
    HRESULT ApplySettings(Settings requested);

    HINSTANCE instance_{};
    HWND window_{};
    HWND settingsWindow_{};
    HWND hotkeyInput_{};
    HWND folderInput_{};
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
};

}
