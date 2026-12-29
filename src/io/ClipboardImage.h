#pragma once

#include "graphics/ImageTypes.h"

namespace screenshot {

struct ClipboardPayload {
    std::vector<std::byte> png;
    std::vector<std::byte> dib;
};

using ClipboardInput = ClipboardPayload;
using ClipboardPinInput = std::variant<ClipboardInput, std::wstring>;
Result<ClipboardPinInput> CopyClipboardPinInput(HWND owner);

/// Prepare Windows DIBV5 and PNG representations off the UI thread.
Result<ClipboardPayload> BuildClipboardPayload(const CpuImage& image);
/// Attempt one UI-thread clipboard write; the caller handles busy retries.
HRESULT TryWriteClipboard(HWND owner, const ClipboardPayload& payload);
HRESULT TryWriteClipboardText(HWND owner, const std::wstring& text);
/// Copy data into owned memory before closing the system clipboard.
Result<ClipboardInput> CopyClipboardImageData(HWND owner);
/// Decode PNG first, then fall back to the copied DIB payload.
Result<CpuImage> DecodeClipboardImage(const ClipboardInput& input);

}
