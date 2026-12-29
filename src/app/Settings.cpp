#include "app/Settings.h"

#include "io/AtomicFile.h"

#include <shlobj.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <cmath>
#include <fstream>

namespace screenshot {
namespace {

using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValue;

std::filesystem::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR value{};
    const auto result = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &value);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(value, CoTaskMemFree);
    return SUCCEEDED(result) ? std::filesystem::path(value) : std::filesystem::path{};
}

Settings DefaultSettings() {
    auto pictures = KnownFolder(FOLDERID_Pictures);
    if (pictures.empty()) {
        pictures = KnownFolder(FOLDERID_Profile);
    }
    return {Hotkey{}, pictures.empty() ? pictures : pictures / L"ScreenshotTool"};
}

}

std::filesystem::path ResolveSettingsPath(bool portable) {
    if (portable) {
        std::wstring executable(32768, L'\0');
        const auto length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
        if (length > 0 && length < executable.size()) {
            executable.resize(length);
            return std::filesystem::path(executable).parent_path() / L"portable-data" / L"settings.json";
        }
        return {};
    }
    const auto directory = KnownFolder(FOLDERID_LocalAppData);
    return directory.empty() ? directory : directory / L"ScreenshotTool" / L"settings.json";
}

Settings LoadSettings(const std::filesystem::path& path) {
    auto settings = DefaultSettings();
    try {
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        const auto length = input.tellg();
        if (length <= 0 || length > 64 * 1024) {
            return settings;
        }
        std::string utf8(static_cast<size_t>(length), '\0');
        input.seekg(0);
        if (!input.read(utf8.data(), static_cast<std::streamsize>(utf8.size()))) {
            return settings;
        }
        const auto json = JsonObject::Parse(winrt::to_hstring(utf8));
        if (json.GetNamedNumber(L"version") != 1) {
            return settings;
        }
        const auto shortcut = json.GetNamedObject(L"captureHotkey");
        const auto modifiers = shortcut.GetNamedNumber(L"modifiers");
        const auto key = shortcut.GetNamedNumber(L"virtualKey");
        const auto directory = std::filesystem::path(json.GetNamedString(L"saveDirectory").c_str());
        constexpr UINT allowed = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
        if (modifiers < 1 || modifiers > allowed || std::floor(modifiers) != modifiers ||
            (static_cast<UINT>(modifiers) & ~allowed) != 0 || key < 1 || key > 255 || std::floor(key) != key) {
            return settings;
        }
        settings.captureHotkey = {static_cast<UINT>(modifiers), static_cast<UINT>(key)};
        if (directory.is_absolute()) {
            settings.saveDirectory = directory;
        }
    } catch (const winrt::hresult_error&) {
        // A broken settings file leaves the defaults available in the tray.
    }
    return settings;
}

HRESULT SaveSettings(const std::filesystem::path& path, const Settings& settings) {
    if (path.empty()) {
        return E_INVALIDARG;
    }
    try {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        if (error) {
            return HRESULT_FROM_WIN32(error.value());
        }
        JsonObject hotkey;
        hotkey.Insert(L"modifiers", JsonValue::CreateNumberValue(settings.captureHotkey.modifiers));
        hotkey.Insert(L"virtualKey", JsonValue::CreateNumberValue(settings.captureHotkey.virtualKey));
        JsonObject json;
        json.Insert(L"version", JsonValue::CreateNumberValue(1));
        json.Insert(L"captureHotkey", hotkey);
        json.Insert(L"saveDirectory", JsonValue::CreateStringValue(settings.saveDirectory.c_str()));

        auto result = AtomicFile::Create(path);
        if (const auto* failure = std::get_if<Failure>(&result)) {
            return failure->code;
        }
        auto& file = std::get<AtomicFile>(result);
        const auto text = winrt::to_string(json.Stringify());
        std::ofstream output(file.TempPath(), std::ios::binary | std::ios::trunc);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        output.close();
        return output ? file.Commit(true) : E_FAIL;
    } catch (const winrt::hresult_error& error) {
        return error.code();
    }
}

}
