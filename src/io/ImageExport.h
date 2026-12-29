#pragma once

#include "graphics/ImageTypes.h"

#include <filesystem>
#include <span>

namespace screenshot {

enum class ImageFormat { Png, Jpeg };
using ImageRowReader = std::function<HRESULT(uint32_t first, uint32_t count, std::span<std::byte> output)>;
HRESULT SavePngRows(uint32_t width, uint32_t height, ImageRowReader rows,
                    const std::filesystem::path& destination, bool overwrite);

/// Encode straight-alpha pixels into an in-memory PNG.
Result<std::vector<std::byte>> EncodePng(const CpuImage& image);
/// Decode the first image frame within the supported size limits.
Result<CpuImage> DecodeImage(std::span<const std::byte> bytes);
/// Encode to a temporary file and publish it only if the write succeeds.
HRESULT SaveImage(const CpuImage& image, ImageFormat format,
                  const std::filesystem::path& destination, bool overwrite);
std::filesystem::path MakeQuickSavePath(const std::filesystem::path& directory,
                                       ImageFormat format, unsigned suffix);

}
