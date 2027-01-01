#pragma once

#include "core/Result.h"
#include "editor/CaptureAppearance.h"
#include "editor/SelectionInteraction.h"

#include <array>
#include <filesystem>

namespace screenshot {

struct Hotkey {
    UINT modifiers = MOD_CONTROL | MOD_ALT;
    UINT virtualKey = 'S';
    bool operator==(const Hotkey&) const = default;
};

enum class QuickSaveFormat { Png, Jpeg };
enum class RecordingAudio { Silent, System, Microphone, Both };
inline constexpr std::array RecordingFrameRates{8u, 16u, 24u, 30u, 48u, 60u};
enum class CaptureDelay { Immediate, Seconds3, Seconds5, Seconds10 };
enum class AfterCaptureMode { Editor, ChooseAction, Copy, QuickSave, Pin };
enum class SelectionBorder { Thin, Standard, Thick };

unsigned CaptureDelaySeconds(CaptureDelay delay) noexcept;

struct Settings {
    Hotkey captureHotkey;
    std::filesystem::path saveDirectory;
    SelectionMode selectionMode{SelectionMode::Rectangle};
    QuickSaveFormat quickSaveFormat{QuickSaveFormat::Png};
    RecordingAudio recordingAudio{RecordingAudio::Silent};
    unsigned recordingFps{30};
    CaptureDelay captureDelay{CaptureDelay::Immediate};
    AfterCaptureMode afterCapture{AfterCaptureMode::Editor};
    bool snapToWindows{true};
    bool showMagnifier{true};
    bool keepEditingAfterOutput{true};
    bool showHints{true};
    SelectionBorder selectionBorder{SelectionBorder::Standard};
    bool copyRecognizedTextDirectly{};
    ImageBorder pinBorder{ImageBorder::Blue};
    std::optional<CaptureAppearance> captureAppearance;
    bool operator==(const Settings&) const = default;
};

/// Resolve the default values for new configurations and the settings reset action.
Settings DefaultSettings();

enum class SettingsSaveResult { Saved, HotkeyUnavailable, WriteFailed };

/// Read versioned user settings, falling back to defaults for unreadable input.
Settings LoadSettings(const std::filesystem::path& path);
/// Publish the complete UTF-8 settings file by replacing it in the same directory.
HRESULT SaveSettings(const std::filesystem::path& path, const Settings& settings);
/// Resolve the user profile or executable-relative portable configuration path.
std::filesystem::path ResolveSettingsPath(bool portable);

}
