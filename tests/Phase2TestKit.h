#pragma once

#include "graphics/ImageTypes.h"
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string_view>

namespace phase2 {
using Test = std::pair<std::string_view, void(*)()>;

inline void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

inline void Put(screenshot::CpuImage& image, int x, int y, screenshot::Bgra8 value) {
    std::memcpy(image.bytes.data() + y * image.stride + x * 4, &value, 4);
}

inline screenshot::CpuImage Solid(int width, int height, screenshot::Bgra8 value) {
    auto image = screenshot::CpuImage::Allocate(width, height);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) Put(image, x, y, value);
    return image;
}

struct TemporaryDirectory {
    std::filesystem::path path;
    TemporaryDirectory() {
        GUID id{};
        winrt::check_hresult(CoCreateGuid(&id));
        wchar_t name[40]{};
        StringFromGUID2(id, name, static_cast<int>(std::size(name)));
        path = std::filesystem::temp_directory_path() / (std::wstring(L"ScreenshotTool-Phase2-") + name);
        std::filesystem::create_directory(path);
    }
    ~TemporaryDirectory() {
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(path, error)) {
            std::filesystem::remove(entry.path(), error);
        }
        std::filesystem::remove(path, error);
    }
};
void AddPinTests(std::vector<Test>& out);
void AddRecognitionTests(std::vector<Test>& out);
void AddLiveCaptureTests(std::vector<Test>& out);
void AddScrollTests(std::vector<Test>& out);
void AddRecordingTests(std::vector<Test>& out);

}
