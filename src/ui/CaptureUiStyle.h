#pragma once

namespace screenshot::capture_ui {

inline constexpr unsigned Panel = 0x17212B;
inline constexpr unsigned Border = 0x354553;
inline constexpr unsigned Text = 0xF2F6F8;
inline constexpr unsigned Muted = 0xB3C1CC;
inline constexpr unsigned Accent = 0x63A9FF;
inline constexpr unsigned AccentHover = 0x8BC0FF;
inline constexpr unsigned AccentPressed = 0x5194E8;
inline constexpr unsigned Field = 0x202E3B;
inline constexpr unsigned Disabled = 0x81909E;
inline constexpr unsigned Hover = 0x263744;
inline constexpr unsigned Active = 0x223F63;
inline constexpr unsigned Pressed = 0x314D6A;
inline constexpr unsigned Shade = 0x131B24;
inline constexpr int ButtonSize = 32;
inline constexpr int ParameterRowGap = 5;
inline constexpr int ParameterRowHeight = 28;
inline constexpr int PanelRadius = 8;
inline constexpr int PanelGap = 8;
inline constexpr int HandleDiameter = 8;
inline constexpr int ResizeReach = 7;
inline constexpr int SampleSide = 11;
inline constexpr float OutlineWidth = 3.f;
inline constexpr wchar_t CaptureFont[] = L"Microsoft YaHei UI";

constexpr int ToPixels(int dip, unsigned dpi) noexcept {
    return (dip * static_cast<int>(dpi) + 48) / 96;
}

}
