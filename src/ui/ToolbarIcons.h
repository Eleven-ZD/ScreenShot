#pragma once

#include <windows.h>

namespace screenshot {

enum class EditorAction;
enum class ArrowEnds;

inline constexpr int ToolbarIconDip = 20;
inline constexpr int MenuIconDip = 16;

enum class ToolbarGlyph : wchar_t {
    ArrowLeft = 0xe048,
    ArrowRight = 0xe049,
    ArrowBoth = 0xe24a,
    ArrowUp = 0xe04a,
    ArrowDown = 0xe042,
    Check = 0xe06c,
    ChevronDown = 0xe06d,
    Copy = 0xe09e,
    Grip = 0xe0eb,
    More = 0xe0b7,
    Pipette = 0xe13b,
    Sliders = 0xe29a,
    RoundedCorner = 0xe648,
    Ratio = 0xe4e8,
    Layers = 0xe529,
    Square = 0xe167,
    Circle = 0xe076,
    Shapes = 0xe4b3,
    StartRecording = 0xe345,
    StopRecording = 0xe083,
    PauseRecording = 0xe07f,
    Play = 0xe13c,
    Volume = 0xe1ab,
    VolumeOff = 0xe1ac,
    Move = 0xe121,
    Scissors = 0xe14e,
    Settings = 0xe154,
    Clock = 0xe087,
    Monitor = 0xe11d,
    Power = 0xe140,
    Close = 0xe1b2
};

HFONT CreateToolbarIconFont(int pixelSize);
ToolbarGlyph ToolbarIcon(EditorAction action) noexcept;
ToolbarGlyph ArrowIcon(ArrowEnds ends) noexcept;
bool DrawToolbarGlyph(HDC dc, HFONT font, ToolbarGlyph glyph, RECT bounds);

}
