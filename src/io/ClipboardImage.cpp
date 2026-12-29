#include "io/ClipboardImage.h"

#include "io/ImageExport.h"

#include <cstring>
#include <span>

namespace screenshot {
namespace {

class ClipboardAccess {
public:
    explicit ClipboardAccess(HWND owner) : open(OpenClipboard(owner) != FALSE) {}
    ~ClipboardAccess() { if (open) CloseClipboard(); }
    const bool open;
};

// Prepare transferable handles before clearing the user's clipboard.
class ClipboardBlock {
public:
    explicit ClipboardBlock(std::span<const std::byte> bytes) {
        if (!bytes.empty()) {
            storage_ = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
        }
        if (storage_) {
            if (void* destination = GlobalLock(storage_)) {
                std::memcpy(destination, bytes.data(), bytes.size());
                GlobalUnlock(storage_);
            } else {
                GlobalFree(std::exchange(storage_, nullptr));
            }
        }
    }

    ClipboardBlock(const ClipboardBlock&) = delete;
    ClipboardBlock& operator=(const ClipboardBlock&) = delete;
    ~ClipboardBlock() { if (storage_) GlobalFree(storage_); }
    explicit operator bool() const noexcept { return storage_ != nullptr; }

    bool Transfer(UINT format) {
        if (!storage_ || !format || !SetClipboardData(format, storage_)) {
            return false;
        }
        storage_ = nullptr;
        return true;
    }

private:
    HGLOBAL storage_{};
};

std::vector<std::byte> CopyBytes(UINT format) {
    if (format && IsClipboardFormatAvailable(format)) {
        if (const auto handle = GetClipboardData(format)) {
            const size_t count = GlobalSize(handle);
            if (count > 0 && count <= 300ull * 1024 * 1024) {
                std::vector<std::byte> bytes(count);
                if (const void* data = GlobalLock(handle)) {
                    std::memcpy(bytes.data(), data, count);
                    GlobalUnlock(handle);
                    return bytes;
                }
            }
        }
    }
    return {};
}

Result<CpuImage> DecodeDib(std::span<const std::byte> bytes) {
    constexpr HRESULT bad = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    if (bytes.size() < sizeof(BITMAPINFOHEADER)) {
        return Failure{bad, L"剪贴板图像头无效。"};
    }
    BITMAPINFOHEADER info{};
    std::memcpy(&info, bytes.data(), sizeof(info));
    if (info.biSize < sizeof(info) || info.biSize > bytes.size() || info.biWidth <= 0 ||
        info.biHeight == INT_MIN || info.biPlanes != 1 ||
        (info.biCompression != BI_RGB && info.biCompression != BI_BITFIELDS) ||
        (info.biBitCount != 1 && info.biBitCount != 4 && info.biBitCount != 8 &&
         info.biBitCount != 16 && info.biBitCount != 24 && info.biBitCount != 32)) {
        return Failure{bad, L"剪贴板位图格式不受支持。"};
    }
    const int height = info.biHeight < 0 ? -info.biHeight : info.biHeight;
    if (!FitsImageLimits({0, 0, info.biWidth, height})) {
        return Failure{bad, L"剪贴板图像尺寸超过支持范围。"};
    }
    const size_t stride = ((static_cast<size_t>(info.biWidth) * info.biBitCount + 31) / 32) * 4;
    const size_t colors = info.biClrUsed ? info.biClrUsed :
        (info.biBitCount <= 8 ? size_t{1} << info.biBitCount : 0);
    const size_t masks = info.biCompression == BI_BITFIELDS && info.biSize == sizeof(info) ? 12 : 0;
    const size_t offset = info.biSize + masks + colors * sizeof(RGBQUAD);
    if (offset > bytes.size() || stride * height > bytes.size() - offset) {
        return Failure{bad, L"剪贴板图像数据不完整。"};
    }
    if (info.biSize >= sizeof(BITMAPV5HEADER) && info.biBitCount == 32 && info.biCompression == BI_BITFIELDS) {
        BITMAPV5HEADER header{};
        std::memcpy(&header, bytes.data(), sizeof(header));
        if (header.bV5RedMask == 0x00ff0000 && header.bV5GreenMask == 0x0000ff00 &&
            header.bV5BlueMask == 0x000000ff && header.bV5AlphaMask == 0xff000000) {
            auto image = CpuImage::Allocate(info.biWidth, height);
            for (int y = 0; y < height; ++y) {
                const int row = info.biHeight < 0 ? y : height - 1 - y;
                std::memcpy(image.bytes.data() + y * image.stride, bytes.data() + offset + row * stride, image.stride);
            }
            return image;
        }
    }
    const auto pixelEnd = offset + stride * height;
    BITMAPFILEHEADER header{};
    header.bfType = 0x4d42;
    header.bfSize = static_cast<DWORD>(sizeof(header) + pixelEnd);
    header.bfOffBits = static_cast<DWORD>(sizeof(header) + offset);
    std::vector<std::byte> bmp(header.bfSize);
    std::memcpy(bmp.data(), &header, sizeof(header));
    std::memcpy(bmp.data() + sizeof(header), bytes.data(), pixelEnd);
    return DecodeImage(bmp);
}

}

Result<ClipboardPayload> BuildClipboardPayload(const CpuImage& image) {
    auto png = EncodePng(image);
    if (auto* failure = std::get_if<Failure>(&png)) {
        return *failure;
    }
    BITMAPV5HEADER header{};
    header.bV5Size = sizeof(header);
    header.bV5Width = image.width;
    header.bV5Height = -image.height;
    header.bV5Planes = 1;
    header.bV5BitCount = 32;
    header.bV5Compression = BI_BITFIELDS;
    header.bV5RedMask = 0x00ff0000;
    header.bV5GreenMask = 0x0000ff00;
    header.bV5BlueMask = 0x000000ff;
    header.bV5AlphaMask = 0xff000000;
    header.bV5CSType = LCS_sRGB;
    const auto stride = static_cast<size_t>(image.width) * 4;
    header.bV5SizeImage = static_cast<DWORD>(stride * image.height);
    std::vector<std::byte> dib(sizeof(header) + header.bV5SizeImage);
    std::memcpy(dib.data(), &header, sizeof(header));
    for (int row = 0; row < image.height; ++row) {
        std::memcpy(dib.data() + sizeof(header) + row * stride, image.bytes.data() + row * image.stride, stride);
    }
    return ClipboardPayload{std::get<std::vector<std::byte>>(std::move(png)), std::move(dib)};
}

HRESULT TryWriteClipboard(HWND owner, const ClipboardPayload& payload) {
    const UINT pngFormat = RegisterClipboardFormatW(L"PNG");
    ClipboardBlock pngBlock(pngFormat ? std::span(payload.png) : std::span<const std::byte>{});
    ClipboardBlock dibBlock(payload.dib);
    if (!pngBlock && !dibBlock) {
        return E_OUTOFMEMORY;
    }
    ClipboardAccess clipboard(owner);
    if (!clipboard.open) {
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    }
    if (!EmptyClipboard()) {
        return LastErrorResult();
    }
    const bool png = pngBlock.Transfer(pngFormat);
    const bool dib = dibBlock.Transfer(CF_DIBV5);
    return png || dib ? S_OK : E_FAIL;
}

HRESULT TryWriteClipboardText(HWND owner, const std::wstring& text) {
    ClipboardBlock block(std::as_bytes(std::span(text.c_str(), text.size() + 1)));
    if (!block) {
        return E_OUTOFMEMORY;
    }
    ClipboardAccess clipboard(owner);
    if (!clipboard.open) {
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    }
    if (!EmptyClipboard()) {
        return LastErrorResult();
    }
    return block.Transfer(CF_UNICODETEXT) ? S_OK : E_FAIL;
}

Result<ClipboardInput> CopyClipboardImageData(HWND owner) {
    ClipboardAccess clipboard(owner);
    if (!clipboard.open) {
        return Failure{HRESULT_FROM_WIN32(ERROR_BUSY), L"剪贴板正在使用。"};
    }
    ClipboardInput input;
    input.png = CopyBytes(RegisterClipboardFormatW(L"PNG"));
    input.dib = CopyBytes(CF_DIBV5);
    if (input.dib.empty()) {
        input.dib = CopyBytes(CF_DIB);
    }
    if (input.png.empty() && input.dib.empty()) {
        return Failure{E_INVALIDARG, L"剪贴板中没有图片。"};
    }
    return input;
}

Result<ClipboardPinInput> CopyClipboardPinInput(HWND owner) {
    ClipboardAccess clipboard(owner);
    if (!clipboard.open) return Failure{HRESULT_FROM_WIN32(ERROR_BUSY), L"剪贴板正在使用。"};
    ClipboardInput input;
    input.png = CopyBytes(RegisterClipboardFormatW(L"PNG"));
    input.dib = CopyBytes(CF_DIBV5);
    if (input.dib.empty()) input.dib = CopyBytes(CF_DIB);
    if (!input.png.empty() || !input.dib.empty()) return ClipboardPinInput(std::move(input));
    const auto data = GetClipboardData(CF_UNICODETEXT);
    if (data && GlobalSize(data) <= 8193 * sizeof(wchar_t)) {
        const auto characters = GlobalSize(data) / sizeof(wchar_t);
        if (const auto text = static_cast<const wchar_t*>(GlobalLock(data))) {
            std::wstring copy(text, wcsnlen_s(text, characters));
            GlobalUnlock(data);
            if (!copy.empty()) return ClipboardPinInput(std::move(copy));
        }
    }
    return Failure{E_INVALIDARG, L"剪贴板中没有可贴图的图片或文本。"};
}

Result<CpuImage> DecodeClipboardImage(const ClipboardInput& input) {
    if (!input.png.empty()) {
        auto result = DecodeImage(input.png);
        if (std::holds_alternative<CpuImage>(result) || input.dib.empty()) {
            return result;
        }
    }
    return DecodeDib(input.dib);
}

}
