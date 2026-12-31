#pragma once

#include <d2d1.h>

#include <optional>

namespace screenshot {

enum class EditorAction;

/// Draw a toolbar glyph on an 18 DIP canvas; an empty action draws the menu glyph.
void DrawToolbarIcon(ID2D1RenderTarget& target, ID2D1Brush& ink, ID2D1StrokeStyle* stroke,
                     std::optional<EditorAction> action, D2D1_POINT_2F origin, float scale);

}
