#pragma once

#include "app/Settings.h"
#include "ui/AppWindowStyle.h"

#include <functional>

namespace screenshot {

/// Edit a settings draft independently of the running capture configuration.
class SettingsWindow {
public:
    using Save = std::function<SettingsSaveResult(Settings)>;
    SettingsWindow(HINSTANCE instance, HWND owner, Save save);
    ~SettingsWindow();
    void Show(const Settings& settings, bool hotkeyRegistered);
    void SyncRecognitionCopy(bool enabled);
    void SyncCaptureAppearance(std::optional<CaptureAppearance> appearance);
    bool CapturingHotkey() const noexcept;

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK HotkeyProc(HWND field, UINT message, WPARAM wParam, LPARAM lParam,
                                       UINT_PTR id, DWORD_PTR ref);
    void CreateControls();
    void Layout();
    void PaintSurface();
    void ShowPage(UINT page);
    void ReadFields();
    void WriteFields();
    void Refresh();
    void Choose(UINT command);
    void Browse();
    void SaveDraft();
    void CloseDraft();

    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    AppWindowStyle style_;
    Save save_;
    Settings original_;
    Settings draft_;
    UINT page_{};
    RectPx navigation_;
    RectPx content_;
    bool hotkeyRegistered_{};
};

/// Return a display name for a registered shortcut.
std::wstring ShortcutLabel(Hotkey hotkey);

}
