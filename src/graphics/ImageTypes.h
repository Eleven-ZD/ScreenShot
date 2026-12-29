#pragma once

#include "capture/ScreenCapture.h"

#include <cstddef>
#include <memory>

namespace screenshot {

struct Bgra8 {
    uint8_t blue{};
    uint8_t green{};
    uint8_t red{};
    uint8_t alpha{};
    bool operator==(const Bgra8&) const = default;
};

/// Top-down sRGB BGRA8 pixels with straight alpha and an explicit row stride.
struct CpuImage {
    int width{};
    int height{};
    size_t stride{};
    std::vector<std::byte> bytes;

    static CpuImage Allocate(int width, int height);
    bool Valid() const noexcept;
    Bgra8 Pixel(PointPx point) const noexcept;
};

using ImageSource = std::variant<std::shared_ptr<const CaptureSnapshot>, std::shared_ptr<const CpuImage>>;

/// Return image-local bounds, even when a capture originated on a negative-coordinate screen.
RectPx ImageBounds(const ImageSource& source) noexcept;

}
