#include "recording/Mp4Writer.h"

#include <mfapi.h>
#include <mfidl.h>

#include <algorithm>
#include <cstring>

namespace screenshot {
namespace {

winrt::com_ptr<IMFMediaType> VideoType(REFGUID format, const RecordingOptions& options) {
    winrt::com_ptr<IMFMediaType> type;
    winrt::check_hresult(MFCreateMediaType(type.put()));
    winrt::check_hresult(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    winrt::check_hresult(type->SetGUID(MF_MT_SUBTYPE, format));
    winrt::check_hresult(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    winrt::check_hresult(MFSetAttributeSize(type.get(), MF_MT_FRAME_SIZE, options.size.x, options.size.y));
    winrt::check_hresult(MFSetAttributeRatio(type.get(), MF_MT_FRAME_RATE, options.fps, 1));
    winrt::check_hresult(MFSetAttributeRatio(type.get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1));
    winrt::check_hresult(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709));
    winrt::check_hresult(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235));
    if (format == MFVideoFormat_H264) winrt::check_hresult(type->SetUINT32(MF_MT_AVG_BITRATE, 8000000));
    return type;
}

winrt::com_ptr<IMFMediaType> AudioType(REFGUID format) {
    winrt::com_ptr<IMFMediaType> type;
    winrt::check_hresult(MFCreateMediaType(type.put()));
    winrt::check_hresult(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    winrt::check_hresult(type->SetGUID(MF_MT_SUBTYPE, format));
    winrt::check_hresult(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000));
    winrt::check_hresult(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2));
    winrt::check_hresult(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16));
    winrt::check_hresult(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, format == MFAudioFormat_PCM ? 192000 : 16000));
    if (format == MFAudioFormat_PCM) {
        winrt::check_hresult(type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4));
    } else {
        winrt::check_hresult(type->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0));
    }
    return type;
}

}

MediaRuntime::MediaRuntime() : status_(MFStartup(MF_VERSION, MFSTARTUP_FULL)) {}
MediaRuntime::~MediaRuntime() { if (SUCCEEDED(status_)) MFShutdown(); }

HRESULT Mp4Writer::Open(const std::filesystem::path& path, const RecordingOptions& options) {
    if (FAILED(runtime_.Status())) return runtime_.Status();
    if (options.size.x < 2 || options.size.y < 2 || options.size.x % 2 || options.size.y % 2 ||
        options.fps < 1 || options.fps > 60) return E_INVALIDARG;
    includeAudio_ = options.loopback || options.microphone;
    if (!options.preferHardware) return Configure(path, options, false);
    auto result = Configure(path, options, true);
    if (FAILED(result)) {
        writer_ = nullptr;
        result = Configure(path, options, false);
    }
    return result;
}

HRESULT Mp4Writer::Configure(const std::filesystem::path& path, const RecordingOptions& options, bool hardware) {
    try {
        winrt::com_ptr<IMFAttributes> attributes;
        winrt::check_hresult(MFCreateAttributes(attributes.put(), 2));
        winrt::check_hresult(attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware));
        winrt::check_hresult(attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4));
        winrt::check_hresult(MFCreateSinkWriterFromURL(path.c_str(), nullptr, attributes.get(), writer_.put()));
        winrt::check_hresult(writer_->AddStream(VideoType(MFVideoFormat_H264, options).get(), &video_));
        winrt::check_hresult(writer_->SetInputMediaType(video_, VideoType(MFVideoFormat_NV12, options).get(), nullptr));
        if (includeAudio_) {
            winrt::check_hresult(writer_->AddStream(AudioType(MFAudioFormat_AAC).get(), &audio_));
            winrt::check_hresult(writer_->SetInputMediaType(audio_, AudioType(MFAudioFormat_PCM).get(), nullptr));
        }
        winrt::check_hresult(writer_->BeginWriting());
        hardware_ = false;
        if (hardware) {
            if (const auto extended = writer_.try_as<IMFSinkWriterEx>()) {
                for (DWORD i = 0; i < 8; ++i) {
                    GUID category{};
                    winrt::com_ptr<IMFTransform> transform;
                    if (FAILED(extended->GetTransformForStream(video_, i, &category, transform.put()))) break;
                    winrt::com_ptr<IMFAttributes> attrs;
                    UINT32 length{};
                    if (category == MFT_CATEGORY_VIDEO_ENCODER && SUCCEEDED(transform->GetAttributes(attrs.put())) &&
                        SUCCEEDED(attrs->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &length))) hardware_ = true;
                }
            }
        }
        return S_OK;
    } catch (const winrt::hresult_error& error) { return error.code(); }
}

HRESULT Mp4Writer::WriteVideo(std::span<const std::byte> nv12, MediaTimestamp clock) {
    return Write(video_, nv12, clock);
}

HRESULT Mp4Writer::WriteAudio(std::span<const int16_t> stereo, MediaTimestamp clock) {
    return includeAudio_ ? Write(audio_, std::as_bytes(stereo), clock) : E_UNEXPECTED;
}

HRESULT Mp4Writer::Write(DWORD stream, std::span<const std::byte> data, MediaTimestamp clock) {
    if (!writer_ || data.empty() || data.size() > MAXDWORD || clock.duration <= 0) return E_INVALIDARG;
    try {
        winrt::com_ptr<IMFSample> sample;
        winrt::com_ptr<IMFMediaBuffer> buffer;
        const auto count = static_cast<DWORD>(data.size());
        winrt::check_hresult(MFCreateSample(sample.put()));
        winrt::check_hresult(MFCreateMemoryBuffer(count, buffer.put()));
        BYTE* out{};
        winrt::check_hresult(buffer->Lock(&out, nullptr, nullptr));
        std::memcpy(out, data.data(), data.size());
        winrt::check_hresult(buffer->Unlock());
        winrt::check_hresult(buffer->SetCurrentLength(count));
        winrt::check_hresult(sample->AddBuffer(buffer.get()));
        winrt::check_hresult(sample->SetSampleTime(clock.time));
        winrt::check_hresult(sample->SetSampleDuration(clock.duration));
        return writer_->WriteSample(stream, sample.get());
    } catch (const winrt::hresult_error& error) { return error.code(); }
}

HRESULT Mp4Writer::Finalize() {
    if (!writer_) return E_UNEXPECTED;
    const auto result = writer_->Finalize();
    writer_ = nullptr;
    return result;
}

std::vector<std::byte> ToNv12(const CpuImage& image, PointPx size) {
    if (!image.Valid() || size.x < 2 || size.y < 2 || size.x % 2 || size.y % 2) return {};
    const auto pixels = static_cast<size_t>(size.x) * size.y;
    std::vector<std::byte> yuv(pixels + pixels / 2);
    const auto byte = [](int value) { return static_cast<std::byte>(std::clamp(value, 0, 255)); };
    for (int y = 0; y < size.y; y += 2) for (int x = 0; x < size.x; x += 2) {
        int r{}, g{}, b{};
        for (int dy = 0; dy < 2; ++dy) for (int dx = 0; dx < 2; ++dx) {
            const auto p = image.Pixel({(x + dx) * image.width / size.x, (y + dy) * image.height / size.y});
            yuv[static_cast<size_t>(y + dy) * size.x + x + dx] = byte(16 + ((47*p.red + 157*p.green + 16*p.blue + 128) >> 8));
            r += p.red; g += p.green; b += p.blue;
        }
        const auto offset = pixels + static_cast<size_t>(y / 2) * size.x + x;
        yuv[offset] = byte(128 + ((-26*r - 87*g + 112*b + 512) >> 10));
        yuv[offset + 1] = byte(128 + ((112*r - 102*g - 10*b + 512) >> 10));
    }
    return yuv;
}

}
