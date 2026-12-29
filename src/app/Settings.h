#pragma once

#include "core/Result.h"

#include <filesystem>

namespace screenshot {

struct Hotkey {
    UINT modifiers = MOD_CONTROL | MOD_ALT;
    UINT virtualKey = 'S';
    bool operator==(const Hotkey&) const = default;
};

struct Settings {
    Hotkey captureHotkey;
    std::filesystem::path saveDirectory;
};

/// Read versioned user settings, falling back to defaults for unreadable input.
Settings LoadSettings(const std::filesystem::path& path);
/// Publish the complete UTF-8 settings file by replacing it in the same directory.
HRESULT SaveSettings(const std::filesystem::path& path, const Settings& settings);
/// Resolve the user profile or executable-relative portable configuration path.
std::filesystem::path ResolveSettingsPath(bool portable);

}
