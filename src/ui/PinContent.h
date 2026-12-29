#pragma once

#include "ui/PinWindow.h"

namespace screenshot {

/// Recognize exact hex and rgb color strings without changing arbitrary clipboard text.
std::optional<Bgra8> ParsePinColor(std::wstring_view text);
Result<PinAsset> BuildTextOrColorPin(ImageRenderer& renderer, std::wstring_view text);
PointPx RotatedPinExtent(PointPx extent, int quarterTurns) noexcept;
CpuImage RotatePinImage(const CpuImage& source, int quarterTurns);
D2D1_MATRIX_3X2_F PinRotation(RectPx bounds, int quarterTurns) noexcept;

}
