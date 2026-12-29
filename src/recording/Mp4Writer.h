#pragma once

#include "graphics/ImageTypes.h"
#include "recording/RecordingClock.h"

#include <mfidl.h>
#include <mfreadwrite.h>
#include <filesystem>

namespace screenshot {

struct RecordingOptions {
    PointPx size;
    unsigned fps{30};
    bool loopback{};
    bool microphone{};
    bool preferHardware{true};
};

/// Initialize Media Foundation for the lifetime of a media worker.
class MediaRuntime {
public:
    MediaRuntime();
    ~MediaRuntime();
    HRESULT Status() const noexcept { return status_; }
private:
    HRESULT status_;
};

/// One sink writer owns the MP4 timeline until Finalize completes.
class Mp4Writer {
public:
    HRESULT Open(const std::filesystem::path& path, const RecordingOptions& options);
    HRESULT WriteVideo(std::span<const std::byte> nv12, MediaTimestamp clock);
    HRESULT WriteAudio(std::span<const int16_t> stereo, MediaTimestamp clock);
    HRESULT Finalize();
    bool Hardware() const noexcept { return hardware_; }

private:
    HRESULT Configure(const std::filesystem::path& path, const RecordingOptions& options, bool hardware);
    HRESULT Write(DWORD stream, std::span<const std::byte> data, MediaTimestamp clock);

    MediaRuntime runtime_;
    winrt::com_ptr<IMFSinkWriter> writer_;
    DWORD video_{};
    DWORD audio_{};
    bool includeAudio_{};
    bool hardware_{};
};

std::vector<std::byte> ToNv12(const CpuImage& image, PointPx size);

}
