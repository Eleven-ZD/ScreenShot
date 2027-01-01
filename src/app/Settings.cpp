#include "app/Settings.h"

#include "io/AtomicFile.h"

#include <shlobj.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <cmath>
#include <fstream>

namespace screenshot {
namespace {

using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValue;
using winrt::Windows::Data::Json::JsonValueType;

std::filesystem::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR value{};
    const auto result = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &value);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owner(value, CoTaskMemFree);
    return SUCCEEDED(result) ? std::filesystem::path(value) : std::filesystem::path{};
}

/// Read an optional field with type checking so one invalid value stays local.
winrt::Windows::Data::Json::IJsonValue Field(const JsonObject& json, const wchar_t* name, JsonValueType type) {
    if (!json.HasKey(name)) return nullptr;
    auto value = json.Lookup(name);
    return value.ValueType() == type ? value : nullptr;
}

template <class Choice>
Choice ReadChoice(const JsonObject& json, const wchar_t* name, Choice fallback, Choice last) {
    const auto value = Field(json, name, JsonValueType::Number);
    if (!value) return fallback;
    const double number = value.GetNumber();
    return number >= 0 && number <= static_cast<int>(last) && std::floor(number) == number
        ? static_cast<Choice>(static_cast<int>(number)) : fallback;
}

bool ReadFlag(const JsonObject& json, const wchar_t* name, bool fallback) {
    const auto value = Field(json, name, JsonValueType::Boolean);
    return value ? value.GetBoolean() : fallback;
}

}

/// Convert the configured capture delay to seconds.
unsigned CaptureDelaySeconds(CaptureDelay delay) noexcept {
    switch (delay) {
    case CaptureDelay::Seconds3: return 3;
    case CaptureDelay::Seconds5: return 5;
    case CaptureDelay::Seconds10: return 10;
    default: return 0;
    }
}

Settings DefaultSettings() {
    auto pictures = KnownFolder(FOLDERID_Pictures);
    if (pictures.empty()) {
        pictures = KnownFolder(FOLDERID_Profile);
    }
    return {Hotkey{}, pictures.empty() ? pictures : pictures / L"ScreenshotTool"};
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
        const auto version = json.GetNamedNumber(L"version", 0);
        if (version != 1 && version != 2) return settings;
        if (const auto value = Field(json, L"captureHotkey", JsonValueType::Object)) {
            const auto shortcut = value.GetObject();
            const auto modifiersField = Field(shortcut, L"modifiers", JsonValueType::Number);
            const auto keyField = Field(shortcut, L"virtualKey", JsonValueType::Number);
            const auto modifiers = modifiersField ? modifiersField.GetNumber() : 0;
            const auto key = keyField ? keyField.GetNumber() : 0;
            constexpr UINT allowed = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
            if (modifiers >= 1 && modifiers <= allowed && std::floor(modifiers) == modifiers &&
                (static_cast<UINT>(modifiers) & ~allowed) == 0 && key >= 1 && key <= 255 && std::floor(key) == key) {
                settings.captureHotkey = {static_cast<UINT>(modifiers), static_cast<UINT>(key)};
            }
        }
        if (const auto value = Field(json, L"saveDirectory", JsonValueType::String)) {
            const std::filesystem::path directory(value.GetString().c_str());
            if (directory.is_absolute()) settings.saveDirectory = directory;
        }
        if (version == 2) {
            settings.selectionMode = ReadChoice(json, L"selectionMode", settings.selectionMode, SelectionMode::MultiWindow);
            settings.quickSaveFormat = ReadChoice(json, L"quickSaveFormat", settings.quickSaveFormat, QuickSaveFormat::Jpeg);
            settings.recordingAudio = ReadChoice(json, L"recordingAudio", settings.recordingAudio, RecordingAudio::Both);
            const auto fps = ReadChoice(json, L"recordingFps", settings.recordingFps, RecordingFrameRates.back());
            if (std::ranges::find(RecordingFrameRates, fps) != RecordingFrameRates.end()) settings.recordingFps = fps;
            settings.captureDelay = ReadChoice(json, L"captureDelay", settings.captureDelay, CaptureDelay::Seconds10);
            settings.afterCapture = ReadChoice(json, L"afterCapture", settings.afterCapture, AfterCaptureMode::Pin);
            settings.snapToWindows = ReadFlag(json, L"snapToWindows", settings.snapToWindows);
            settings.showMagnifier = ReadFlag(json, L"showMagnifier", settings.showMagnifier);
            settings.keepEditingAfterOutput = ReadFlag(json, L"keepEditingAfterOutput", settings.keepEditingAfterOutput);
            settings.showHints = ReadFlag(json, L"showHints", settings.showHints);
            settings.copyRecognizedTextDirectly = ReadFlag(json, L"copyRecognizedTextDirectly", settings.copyRecognizedTextDirectly);
            settings.selectionBorder = ReadChoice(json, L"selectionBorder", settings.selectionBorder, SelectionBorder::Thick);
            settings.pinBorder = ReadChoice(json, L"pinBorder", settings.pinBorder, ImageBorder::Blue);
            if (const auto value = Field(json, L"captureAppearance", JsonValueType::Object)) {
                const auto look = value.GetObject();
                settings.captureAppearance = CaptureAppearance{
                    ReadChoice(look, L"radius", 0, MaxCaptureRadius),
                    ReadChoice(look, L"shadow", 0u, static_cast<unsigned>(MaxCaptureShadow)),
                    ReadChoice(look, L"border", ImageBorder::None, ImageBorder::Blue),
                    std::max(1u, ReadChoice(look, L"borderWidth", 2u, static_cast<unsigned>(MaxCaptureBorder)))
                };
            }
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
        json.Insert(L"version", JsonValue::CreateNumberValue(2));
        json.Insert(L"captureHotkey", hotkey);
        json.Insert(L"saveDirectory", JsonValue::CreateStringValue(settings.saveDirectory.c_str()));
        json.Insert(L"selectionMode", JsonValue::CreateNumberValue(static_cast<int>(settings.selectionMode)));
        json.Insert(L"quickSaveFormat", JsonValue::CreateNumberValue(static_cast<int>(settings.quickSaveFormat)));
        json.Insert(L"recordingAudio", JsonValue::CreateNumberValue(static_cast<int>(settings.recordingAudio)));
        json.Insert(L"recordingFps", JsonValue::CreateNumberValue(settings.recordingFps));
        json.Insert(L"captureDelay", JsonValue::CreateNumberValue(static_cast<int>(settings.captureDelay)));
        json.Insert(L"afterCapture", JsonValue::CreateNumberValue(static_cast<int>(settings.afterCapture)));
        json.Insert(L"snapToWindows", JsonValue::CreateBooleanValue(settings.snapToWindows));
        json.Insert(L"showMagnifier", JsonValue::CreateBooleanValue(settings.showMagnifier));
        json.Insert(L"keepEditingAfterOutput", JsonValue::CreateBooleanValue(settings.keepEditingAfterOutput));
        json.Insert(L"showHints", JsonValue::CreateBooleanValue(settings.showHints));
        json.Insert(L"copyRecognizedTextDirectly", JsonValue::CreateBooleanValue(settings.copyRecognizedTextDirectly));
        json.Insert(L"selectionBorder", JsonValue::CreateNumberValue(static_cast<int>(settings.selectionBorder)));
        json.Insert(L"pinBorder", JsonValue::CreateNumberValue(static_cast<int>(settings.pinBorder)));
        if (const auto appearance = settings.captureAppearance) {
            JsonObject look;
            look.Insert(L"radius", JsonValue::CreateNumberValue(appearance->radius));
            look.Insert(L"shadow", JsonValue::CreateNumberValue(appearance->shadow));
            look.Insert(L"border", JsonValue::CreateNumberValue(static_cast<int>(appearance->border)));
            look.Insert(L"borderWidth", JsonValue::CreateNumberValue(appearance->borderWidth));
            json.Insert(L"captureAppearance", look);
        }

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
