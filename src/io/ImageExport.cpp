#include "io/ImageExport.h"

#include "io/AtomicFile.h"

#include <shlwapi.h>
#include <wincodec.h>

#include <algorithm>
#include <cwchar>
#include <limits>

namespace screenshot {
namespace {

winrt::com_ptr<IWICImagingFactory> Factory() {
    winrt::com_ptr<IWICImagingFactory> factory;
    winrt::check_hresult(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(factory.put())));
    return factory;
}

void Encode(IWICImagingFactory* factory, IStream* stream, const CpuImage& image, ImageFormat format) {
    if (!image.Valid() || image.stride > UINT_MAX || image.bytes.size() > UINT_MAX) {
        winrt::throw_hresult(E_INVALIDARG);
    }
    const bool jpeg = format == ImageFormat::Jpeg;
    const auto container = jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng;
    winrt::com_ptr<IWICBitmapEncoder> encoder;
    winrt::check_hresult(factory->CreateEncoder(container, nullptr, encoder.put()));
    winrt::check_hresult(encoder->Initialize(stream, WICBitmapEncoderNoCache));

    winrt::com_ptr<IWICBitmapFrameEncode> frame;
    winrt::com_ptr<IPropertyBag2> options;
    winrt::check_hresult(encoder->CreateNewFrame(frame.put(), options.put()));
    if (jpeg && options) {
        wchar_t optionName[] = L"ImageQuality";
        PROPBAG2 quality{};
        quality.pstrName = optionName;
        VARIANT value{};
        V_VT(&value) = VT_R4;
        V_R4(&value) = 0.92f;
        winrt::check_hresult(options->Write(1, &quality, &value));
    }
    winrt::check_hresult(frame->Initialize(options.get()));
    winrt::check_hresult(frame->SetSize(image.width, image.height));
    GUID pixels = jpeg ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
    winrt::check_hresult(frame->SetPixelFormat(&pixels));
    if (jpeg && pixels == GUID_WICPixelFormat24bppBGR) {
        const auto stride = static_cast<UINT>(image.width) * 3;
        std::vector<BYTE> row(stride);
        for (int y = 0; y < image.height; ++y) {
            const auto* from = reinterpret_cast<const uint8_t*>(image.bytes.data() + y * image.stride);
            for (size_t x = 0; x < row.size(); x += 3, from += 4) {
                for (size_t channel = 0; channel < 3; ++channel) {
                    row[x + channel] = static_cast<BYTE>((from[channel] * from[3] + 255 * (255 - from[3]) + 127) / 255);
                }
            }
            winrt::check_hresult(frame->WritePixels(1, stride, stride, row.data()));
        }
    } else if (!jpeg && pixels == GUID_WICPixelFormat32bppBGRA) {
        winrt::check_hresult(frame->WritePixels(image.height, static_cast<UINT>(image.stride),
            static_cast<UINT>(image.bytes.size()), reinterpret_cast<BYTE*>(const_cast<std::byte*>(image.bytes.data()))));
    } else {
        winrt::throw_hresult(WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT);
    }
    winrt::check_hresult(frame->Commit());
    winrt::check_hresult(encoder->Commit());
}

}

Result<std::vector<std::byte>> EncodePng(const CpuImage& image) {
    try {
        winrt::com_ptr<IStream> stream;
        winrt::check_hresult(CreateStreamOnHGlobal(nullptr, TRUE, stream.put()));
        Encode(Factory().get(), stream.get(), image, ImageFormat::Png);
        STATSTG status{};
        winrt::check_hresult(stream->Stat(&status, STATFLAG_NONAME));
        if (status.cbSize.QuadPart > ULONG_MAX) {
            return Failure{E_OUTOFMEMORY, L"PNG 数据过大。"};
        }
        std::vector<std::byte> bytes(static_cast<size_t>(status.cbSize.QuadPart));
        winrt::check_hresult(stream->Seek({}, STREAM_SEEK_SET, nullptr));
        ULONG read{};
        const auto count = static_cast<ULONG>(bytes.size());
        winrt::check_hresult(stream->Read(bytes.data(), count, &read));
        if (read != count) {
            return Failure{E_FAIL, L"无法读取 PNG 编码结果。"};
        }
        return bytes;
    } catch (const winrt::hresult_error& error) {
        return Failure{error.code(), L"无法编码 PNG 图片。"};
    }
}

Result<CpuImage> DecodeImage(std::span<const std::byte> bytes) {
    if (bytes.empty() || bytes.size() > UINT_MAX) {
        return Failure{E_INVALIDARG, L"图片数据为空或过大。"};
    }
    try {
        const auto factory = Factory();
        winrt::com_ptr<IStream> stream;
        stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(bytes.data()), static_cast<UINT>(bytes.size())));
        if (!stream) {
            return Failure{E_OUTOFMEMORY, L"无法打开图片数据。"};
        }
        winrt::com_ptr<IWICBitmapDecoder> decoder;
        winrt::check_hresult(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand,
                                                             decoder.put()));
        winrt::com_ptr<IWICBitmapFrameDecode> frame;
        winrt::check_hresult(decoder->GetFrame(0, frame.put()));
        UINT width{}, height{};
        winrt::check_hresult(frame->GetSize(&width, &height));
        auto image = width <= INT_MAX && height <= INT_MAX
            ? CpuImage::Allocate(static_cast<int>(width), static_cast<int>(height)) : CpuImage{};
        if (!image.Valid()) {
            return Failure{E_INVALIDARG, L"图片尺寸超过支持范围。"};
        }
        winrt::com_ptr<IWICFormatConverter> converter;
        winrt::check_hresult(factory->CreateFormatConverter(converter.put()));
        winrt::check_hresult(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppBGRA,
            WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom));
        winrt::check_hresult(converter->CopyPixels(nullptr, static_cast<UINT>(image.stride),
            static_cast<UINT>(image.bytes.size()), reinterpret_cast<BYTE*>(image.bytes.data())));
        return image;
    } catch (const winrt::hresult_error& error) {
        return Failure{error.code(), L"无法读取图片。"};
    }
}

HRESULT SavePngRows(uint32_t width, uint32_t height, ImageRowReader rows,
                    const std::filesystem::path& destination, bool overwrite) {
    if (!width || !height || width > UINT_MAX / 4) return E_INVALIDARG;
    auto created = AtomicFile::Create(destination);
    if (const auto* failure = std::get_if<Failure>(&created)) return failure->code;
    auto& file = std::get<AtomicFile>(created);
    try {
        const auto factory = Factory();
        {
            winrt::com_ptr<IWICStream> stream;
            winrt::check_hresult(factory->CreateStream(stream.put()));
            winrt::check_hresult(stream->InitializeFromFilename(file.TempPath().c_str(), GENERIC_WRITE));
            winrt::com_ptr<IWICBitmapEncoder> encoder;
            winrt::check_hresult(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put()));
            winrt::check_hresult(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
            winrt::com_ptr<IWICBitmapFrameEncode> frame;
            winrt::check_hresult(encoder->CreateNewFrame(frame.put(), nullptr));
            winrt::check_hresult(frame->Initialize(nullptr));
            winrt::check_hresult(frame->SetSize(width, height));
            auto format = GUID_WICPixelFormat32bppBGRA;
            winrt::check_hresult(frame->SetPixelFormat(&format));
            if (format != GUID_WICPixelFormat32bppBGRA) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
            const UINT stride = width * 4;
            const UINT batch = std::min<UINT>(32, std::max<UINT>(1, 1024 * 1024 / stride));
            std::vector<std::byte> bytes(static_cast<size_t>(stride) * batch);
            for (UINT first = 0; first < height;) {
                const UINT count = std::min(batch, height - first);
                const UINT size = stride * count;
                winrt::check_hresult(rows(first, count, std::span(bytes).first(size)));
                winrt::check_hresult(frame->WritePixels(count, stride, size, reinterpret_cast<BYTE*>(bytes.data())));
                first += count;
            }
            winrt::check_hresult(frame->Commit());
            winrt::check_hresult(encoder->Commit());
        }
        return file.Commit(overwrite);
    } catch (const winrt::hresult_error& error) {
        return error.code();
    } catch (...) { return E_FAIL; }
}

HRESULT SaveImage(const CpuImage& image, ImageFormat format,
                  const std::filesystem::path& destination, bool overwrite) {
    auto created = AtomicFile::Create(destination);
    if (const auto* failure = std::get_if<Failure>(&created)) {
        return failure->code;
    }
    auto& file = std::get<AtomicFile>(created);
    try {
        const auto factory = Factory();
        {
            winrt::com_ptr<IWICStream> stream;
            winrt::check_hresult(factory->CreateStream(stream.put()));
            winrt::check_hresult(stream->InitializeFromFilename(file.TempPath().c_str(), GENERIC_WRITE));
            Encode(factory.get(), stream.get(), image, format);
        }
        return file.Commit(overwrite);
    } catch (const winrt::hresult_error& error) {
        return error.code();
    }
}

std::filesystem::path MakeQuickSavePath(const std::filesystem::path& directory,
                                       ImageFormat format, unsigned suffix) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t timestamp[32]{};
    swprintf_s(timestamp, L"%04u%02u%02u-%02u%02u%02u", now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    std::wstring name = std::wstring(L"Screenshot-") + timestamp;
    if (suffix) {
        name += L"-" + std::to_wstring(suffix);
    }
    name += format == ImageFormat::Png ? L".png" : L".jpg";
    return directory / name;
}

}
