#pragma once

#include <windows.h>

namespace screenshot {

enum class EditorAction;

enum class ToolbarGlyph : wchar_t {
    ArrowLeft = 0xe048,
    ArrowRight = 0xe049,
    ArrowBoth = 0xe1c6,
    Check = 0xe06c,
    ChevronDown = 0xe06d,
    Copy = 0xe09e,
    Grip = 0xe0eb,
    More = 0xe0b6,
    Pipette = 0xe13b,
    Sliders = 0xe29a,
    RoundedCorner = 0xe648,
    Ratio = 0xe4e8,
    Layers = 0xe529,
    Square = 0xe167,
    StopRecording = 0xe083,
    PauseRecording = 0xe07f,
    Play = 0xe13c,
    Volume = 0xe1ab,
    VolumeOff = 0xe1ac,
    Move = 0xe121,
    Close = 0xe1b2
};

HFONT CreateToolbarIconFont(int pixelSize);
ToolbarGlyph ToolbarIcon(EditorAction action) noexcept;
bool DrawToolbarGlyph(HDC dc, HFONT font, ToolbarGlyph glyph, RECT bounds);

}
