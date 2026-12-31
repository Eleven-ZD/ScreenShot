#pragma once

#include "core/Geometry.h"

#include <array>

namespace screenshot {

enum class ImageBorder { None, Dark, Light, Blue };

inline constexpr std::array ImageBorderNames{L"无边框", L"石墨色", L"白色", L"蓝色"};
inline constexpr std::array CaptureAspectNames{L"自由比例", L"1:1", L"4:3", L"3:2", L"16:9", L"9:16"};
inline constexpr std::array CaptureAspects{PointPx{}, PointPx{1, 1}, PointPx{4, 3},
    PointPx{3, 2}, PointPx{16, 9}, PointPx{9, 16}};
inline constexpr std::array<unsigned, 4> ImageBorderColors{0, 0x263340, 0xEDF2F7, 0x438DF5};
inline constexpr int MaxCaptureRadius = 64;
inline constexpr int MaxCaptureShadow = 40;
inline constexpr int MaxCaptureBorder = 12;

struct CaptureAppearance {
    int radius{};
    unsigned shadow{};
    ImageBorder border{};
    unsigned borderWidth{2};
    bool operator==(const CaptureAppearance&) const = default;
};

constexpr int BorderGlowPadding(CaptureAppearance appearance) noexcept {
    return appearance.border == ImageBorder::None ? 0 : 6 + 2 * static_cast<int>(appearance.borderWidth);
}

constexpr int AppearancePadding(CaptureAppearance appearance) noexcept {
    const int glow = BorderGlowPadding(appearance);
    const int shadow = static_cast<int>(appearance.shadow);
    return glow > shadow ? glow : shadow;
}

inline RectPx DecoratedBounds(RectPx crop, CaptureAppearance appearance) noexcept {
    const int padding = AppearancePadding(appearance);
    return {crop.left - padding, crop.top - padding, crop.right + padding, crop.bottom + padding};
}

}
