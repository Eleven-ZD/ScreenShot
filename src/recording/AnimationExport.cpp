#include "recording/AnimationExport.h"
#include "io/AtomicFile.h"

#include <mfapi.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>

#include <gif_lib.h>
#include <webp/encode.h>

namespace screenshot {

HRESULT SaveRecording(const RecordingArtifact& source, const std::filesystem::path& destination, bool overwrite) {
    auto created = AtomicFile::Create(destination);
    if (const auto* failure = std::get_if<Failure>(&created)) return failure->code;
    auto& file = std::get<AtomicFile>(created);
    std::error_code error;
    if (!std::filesystem::copy_file(source.Path(), file.TempPath(), std::filesystem::copy_options::overwrite_existing, error)) {
        return error ? HRESULT_FROM_WIN32(error.value()) : E_FAIL;
    }
    return file.Commit(overwrite);
}

namespace {

class GifWriter {
public:
    ~GifWriter() { Close(); }
    HRESULT Open(std::ostream& output, PointPx size) {
        file_ = EGifOpen(&output, [](GifFileType* file, const GifByteType* bytes, int count) {
            auto& stream = *static_cast<std::ostream*>(file->UserData);
            stream.write(reinterpret_cast<const char*>(bytes), count);
            return stream ? count : 0;
        }, nullptr);
        if (!file_) return E_FAIL;
        EGifSetGifVersion(file_, true);
        std::array<GifColorType, 256> colors{};
        for (int index = 0; index < 256; ++index) {
            colors[index] = {static_cast<GifByteType>(((index >> 5) & 7) * 255 / 7),
                             static_cast<GifByteType>(((index >> 2) & 7) * 255 / 7),
                             static_cast<GifByteType>((index & 3) * 255 / 3)};
        }
        std::unique_ptr<ColorMapObject, decltype(&GifFreeMapObject)> map(GifMakeMapObject(256, colors.data()), GifFreeMapObject);
        if (!map || EGifPutScreenDesc(file_, size.x, size.y, 8, 0, map.get()) == GIF_ERROR) return E_FAIL;
        const GifByteType loop[] = {1, 0, 0};
        return EGifPutExtensionLeader(file_, APPLICATION_EXT_FUNC_CODE) == GIF_OK &&
               EGifPutExtensionBlock(file_, 11, "NETSCAPE2.0") == GIF_OK &&
               EGifPutExtensionBlock(file_, 3, loop) == GIF_OK &&
               EGifPutExtensionTrailer(file_) == GIF_OK ? S_OK : E_FAIL;
    }

    HRESULT Frame(const CpuImage& image, int centiseconds) {
        GraphicsControlBlock control{DISPOSAL_UNSPECIFIED, false, std::clamp(centiseconds, 1, 65535), NO_TRANSPARENT_COLOR};
        GifByteType bytes[4]{};
        EGifGCBToExtension(&control, bytes);
        if (EGifPutExtension(file_, GRAPHICS_EXT_FUNC_CODE, 4, bytes) == GIF_ERROR ||
            EGifPutImageDesc(file_, 0, 0, image.width, image.height, false, nullptr) == GIF_ERROR) return E_FAIL;
        std::vector<GifPixelType> row(image.width);
        for (int y = 0; y < image.height; ++y) {
            const auto* source = reinterpret_cast<const uint8_t*>(image.bytes.data() + y * image.stride);
            for (int x = 0; x < image.width; ++x, source += 4) {
                row[x] = static_cast<GifPixelType>((source[2] & 0xe0) | ((source[1] & 0xe0) >> 3) | (source[0] >> 6));
            }
            if (EGifPutLine(file_, row.data(), image.width) == GIF_ERROR) return E_FAIL;
        }
        return S_OK;
    }

    HRESULT Close() {
        if (!file_) return S_OK;
        int error{};
        return EGifCloseFile(std::exchange(file_, nullptr), &error) == GIF_OK ? S_OK : E_FAIL;
    }

private:
    GifFileType* file_{};
};

void Little(std::ostream& out, uint32_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) out.put(static_cast<char>((value >> (8 * i)) & 255));
}

class WebpWriter {
public:
    explicit WebpWriter(std::ostream& output) : out_(output) {}

    HRESULT Open(PointPx size) {
        out_.write("RIFF", 4); Little(out_, 0, 4); out_.write("WEBPVP8X", 8);
        Little(out_, 10, 4); Little(out_, 2, 4);
        Little(out_, size.x - 1, 3); Little(out_, size.y - 1, 3);
        out_.write("ANIM", 4); Little(out_, 6, 4); Little(out_, 0, 4); Little(out_, 0, 2);
        return out_ ? S_OK : E_FAIL;
    }

    HRESULT Frame(const CpuImage& image, int milliseconds) {
        uint8_t* raw{};
        const auto size = WebPEncodeBGRA(reinterpret_cast<const uint8_t*>(image.bytes.data()), image.width, image.height,
                                         static_cast<int>(image.stride), 82.0f, &raw);
        std::unique_ptr<uint8_t, decltype(&WebPFree)> encoded(raw, WebPFree);
        // Opaque recording frames have a single VP8 chunk after the RIFF header.
        if (size < 20 || std::memcmp(raw + 12, "VP8 ", 4) || size - 12 > UINT32_MAX - 16) return E_FAIL;
        const auto position = out_.tellp();
        if (position < 0 || static_cast<uint64_t>(position) + size + 12 > UINT32_MAX) return E_OUTOFMEMORY;
        out_.write("ANMF", 4); Little(out_, static_cast<uint32_t>(16 + size - 12), 4);
        Little(out_, 0, 3); Little(out_, 0, 3);
        Little(out_, image.width - 1, 3); Little(out_, image.height - 1, 3);
        Little(out_, std::clamp(milliseconds, 1, 0xffffff), 3); Little(out_, 2, 1);
        out_.write(reinterpret_cast<const char*>(raw + 12), size - 12);
        return out_ ? S_OK : E_FAIL;
    }

    HRESULT Close() {
        const auto position = out_.tellp();
        if (position < 12 || static_cast<uint64_t>(position) - 8 > UINT32_MAX) return E_FAIL;
        out_.seekp(4, std::ios::beg);
        Little(out_, static_cast<uint32_t>(position) - 8, 4);
        out_.seekp(position);
        return out_ ? S_OK : E_FAIL;
    }

private:
    std::ostream& out_;
};

CpuImage ReadImage(IMFSample* sample, PointPx native, PointPx output, LONG fallbackStride) {
    winrt::com_ptr<IMFMediaBuffer> buffer;
    winrt::check_hresult(sample->ConvertToContiguousBuffer(buffer.put()));
    auto image = CpuImage::Allocate(output.x, output.y);
    auto copy = [&](const BYTE* base, LONG stride) {
        for (int y = 0; y < output.y; ++y) {
            const auto* row = base + static_cast<ptrdiff_t>(y * native.y / output.y) * stride;
            auto* into = reinterpret_cast<BYTE*>(image.bytes.data() + y * image.stride);
            for (int x = 0; x < output.x; ++x, into += 4) {
                std::memcpy(into, row + (x * native.x / output.x) * 4, 3);
                into[3] = 255;
            }
        }
    };
    if (const auto twoD = buffer.try_as<IMF2DBuffer>()) {
        BYTE* pixels{};
        LONG stride{};
        winrt::check_hresult(twoD->Lock2D(&pixels, &stride));
        copy(pixels, stride);
        twoD->Unlock2D();
    } else {
        BYTE* pixels{};
        DWORD length{};
        winrt::check_hresult(buffer->Lock(&pixels, nullptr, &length));
        const auto stride = static_cast<uint64_t>(std::abs(static_cast<int64_t>(fallbackStride)));
        if (stride < static_cast<uint64_t>(native.x) * 4 || stride * native.y > length) {
            buffer->Unlock();
            winrt::throw_hresult(E_FAIL);
        }
        copy(fallbackStride < 0 ? pixels + stride * (native.y - 1) : pixels, fallbackStride);
        buffer->Unlock();
    }
    return image;
}

}

HRESULT ExportAnimation(const RecordingArtifact& source, const AnimationOptions& options,
                        const std::filesystem::path& destination, bool overwrite, std::stop_token stop) {
    if (!options.fps || options.fps > 30 || !options.maxWidth) return E_INVALIDARG;
    if (stop.stop_requested()) return E_ABORT;
    MediaRuntime runtime;
    if (FAILED(runtime.Status())) return runtime.Status();
    auto created = AtomicFile::Create(destination);
    if (const auto* failure = std::get_if<Failure>(&created)) return failure->code;
    auto& temp = std::get<AtomicFile>(created);
    try {
        winrt::com_ptr<IMFAttributes> settings;
        winrt::check_hresult(MFCreateAttributes(settings.put(), 1));
        winrt::check_hresult(settings->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE));
        winrt::com_ptr<IMFSourceReader> reader;
        winrt::check_hresult(MFCreateSourceReaderFromURL(source.Path().c_str(), settings.get(), reader.put()));
        constexpr auto videoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
        winrt::check_hresult(reader->SetStreamSelection(static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS), FALSE));
        winrt::check_hresult(reader->SetStreamSelection(videoStream, TRUE));
        winrt::com_ptr<IMFMediaType> type;
        winrt::check_hresult(MFCreateMediaType(type.put()));
        winrt::check_hresult(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
        winrt::check_hresult(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32));
        winrt::check_hresult(reader->SetCurrentMediaType(videoStream, nullptr, type.get()));
        type = nullptr;
        winrt::check_hresult(reader->GetCurrentMediaType(videoStream, type.put()));
        UINT32 w{}, h{}, rawStride{};
        winrt::check_hresult(MFGetAttributeSize(type.get(), MF_MT_FRAME_SIZE, &w, &h));
        if (w > 16384 || h > 16384 || !w || !h) return E_INVALIDARG;
        const PointPx native{static_cast<int>(w), static_cast<int>(h)};
        const unsigned width = std::min(w, options.maxWidth);
        const PointPx output{static_cast<int>(width), std::max(1, static_cast<int>(static_cast<uint64_t>(h) * width / w))};
        const LONG stride = SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &rawStride))
            ? static_cast<LONG>(rawStride) : native.x * 4;
        std::ofstream stream(temp.TempPath(), std::ios::binary | std::ios::trunc);
        if (!stream) return E_FAIL;
        GifWriter gif;
        WebpWriter webp(stream);
        const bool asGif = options.format == AnimationFormat::Gif;
        winrt::check_hresult(asGif ? gif.Open(stream, output) : webp.Open(output));
        const auto write = [&](const CpuImage& image, int64_t from, int64_t to) {
            // Quantize cumulative boundaries to avoid accumulating GIF rounding error.
            const auto delay = asGif ? (to + 50000) / 100000 - (from + 50000) / 100000
                                     : to / 10000 - from / 10000;
            if (delay <= 0) return S_OK;
            return asGif ? gif.Frame(image, static_cast<int>(delay)) : webp.Frame(image, static_cast<int>(delay));
        };
        RecordingClock timeline(0, options.fps);
        CpuImage previous;
        uint64_t index{};
        for (;;) {
            if (stop.stop_requested()) return E_ABORT;
            DWORD flags{};
            LONGLONG time{};
            winrt::com_ptr<IMFSample> sample;
            winrt::check_hresult(reader->ReadSample(videoStream, 0, nullptr,
                                                       &flags, &time, sample.put()));
            const bool end = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
            const int64_t nextTime = end ? source.duration : time;
            while (previous.Valid() && timeline.VideoAt(index).time < nextTime) {
                if (stop.stop_requested()) return E_ABORT;
                const auto tick = timeline.VideoAt(index++);
                const auto next = std::min(tick.time + tick.duration, source.duration);
                winrt::check_hresult(write(previous, tick.time, next));
            }
            if (end) break;
            if (sample) previous = ReadImage(sample.get(), native, output, stride);
        }
        if (!index) return E_FAIL;
        winrt::check_hresult(asGif ? gif.Close() : webp.Close());
        stream.close();
        if (!stream) return E_FAIL;
        return stop.stop_requested() ? E_ABORT : temp.Commit(overwrite);
    } catch (const winrt::hresult_error& error) { return error.code(); }
      catch (...) { return E_FAIL; }
}

}
