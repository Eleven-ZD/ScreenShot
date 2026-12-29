#include "recording/WasapiCapture.h"

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace screenshot {
namespace {

float AudioValue(const BYTE* address, unsigned bits, bool floating) {
    if (floating && bits == 32) {
        float value{};
        std::memcpy(&value, address, sizeof(value));
        return std::isfinite(value) ? value : 0;
    }
    if (bits == 16) {
        int16_t value{};
        std::memcpy(&value, address, sizeof(value));
        return value / 32768.0f;
    }
    if (bits == 24) {
        const uint32_t raw = address[0] | static_cast<uint32_t>(address[1]) << 8 | static_cast<uint32_t>(address[2]) << 16;
        return static_cast<int32_t>(raw << 8) / 2147483648.0f;
    }
    if (bits == 32) {
        int32_t value{};
        std::memcpy(&value, address, sizeof(value));
        return value / 2147483648.0f;
    }
    return bits == 8 ? (address[0] - 128) / 128.0f : 0;
}

void CaptureAudio(bool loopback, HANDLE stop, const std::function<void(AudioChunk)>& callback) {
    winrt::com_ptr<IMMDeviceEnumerator> devices;
    winrt::check_hresult(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                         IID_PPV_ARGS(devices.put())));
    winrt::com_ptr<IMMDevice> endpoint;
    winrt::check_hresult(devices->GetDefaultAudioEndpoint(loopback ? eRender : eCapture, eConsole, endpoint.put()));
    winrt::com_ptr<IAudioClient> client;
    winrt::check_hresult(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, client.put_void()));
    WAVEFORMATEX* raw{};
    winrt::check_hresult(client->GetMixFormat(&raw));
    const std::unique_ptr<WAVEFORMATEX, decltype(&CoTaskMemFree)> format(raw, CoTaskMemFree);
    const auto subformat = raw->wFormatTag == WAVE_FORMAT_EXTENSIBLE && raw->cbSize >= 22
        ? reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(raw)->SubFormat
        : raw->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM;
    if (!raw->nChannels || !raw->nSamplesPerSec || !raw->wBitsPerSample ||
        (subformat != KSDATAFORMAT_SUBTYPE_PCM && subformat != KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) winrt::throw_hresult(E_NOTIMPL);
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | (loopback ? AUDCLNT_STREAMFLAGS_LOOPBACK : 0);
    winrt::check_hresult(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 1000000, 0, raw, nullptr));
    winrt::handle event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!event) winrt::throw_last_error();
    winrt::check_hresult(client->SetEventHandle(event.get()));
    winrt::com_ptr<IAudioCaptureClient> source;
    winrt::check_hresult(client->GetService(IID_PPV_ARGS(source.put())));
    winrt::check_hresult(client->Start());
    const HANDLE handles[] = {stop, event.get()};
    while (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
        UINT32 frames{};
        winrt::check_hresult(source->GetNextPacketSize(&frames));
        while (frames) {
            BYTE* data{};
            DWORD flagsOut{};
            UINT64 qpc{};
            UINT32 count{};
            winrt::check_hresult(source->GetBuffer(&data, &count, &flagsOut, nullptr, &qpc));
            AudioChunk chunk{static_cast<int64_t>(qpc), raw->nSamplesPerSec, raw->nChannels, {}};
            try {
                chunk.samples.resize(static_cast<size_t>(count) * chunk.channels);
                if (data && !(flagsOut & AUDCLNT_BUFFERFLAGS_SILENT)) {
                    for (UINT32 frame = 0; frame < count; ++frame) for (unsigned c = 0; c < chunk.channels; ++c) {
                        const auto* sample = data + frame * raw->nBlockAlign + c * (raw->wBitsPerSample / 8);
                        chunk.samples[static_cast<size_t>(frame) * chunk.channels + c] =
                            AudioValue(sample, raw->wBitsPerSample, subformat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
                    }
                }
            } catch (...) {
                source->ReleaseBuffer(count);
                throw;
            }
            winrt::check_hresult(source->ReleaseBuffer(count));
            if (flagsOut & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) {
                LARGE_INTEGER current{}, frequency{};
                QueryPerformanceCounter(&current);
                QueryPerformanceFrequency(&frequency);
                chunk.qpc = current.QuadPart / frequency.QuadPart * 10000000 +
                    current.QuadPart % frequency.QuadPart * 10000000 / frequency.QuadPart -
                    static_cast<int64_t>(count) * 10000000 / raw->nSamplesPerSec;
            }
            callback(std::move(chunk));
            winrt::check_hresult(source->GetNextPacketSize(&frames));
        }
    }
    client->Stop();
}

}

WasapiCapture::~WasapiCapture() { Stop(); }

void WasapiCapture::Start(bool loopback, std::function<void(AudioChunk)> audio, std::function<void(HRESULT)> failure) {
    Stop();
    stop_.attach(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!stop_) { failure(LastErrorResult()); return; }
    worker_ = std::thread([stop = stop_.get(), loopback, audio = std::move(audio), failure = std::move(failure)] {
        const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (FAILED(result)) { failure(result); return; }
        try { CaptureAudio(loopback, stop, audio); }
        catch (const winrt::hresult_error& error) { failure(error.code()); }
        catch (...) { failure(E_FAIL); }
        CoUninitialize();
    });
}

void WasapiCapture::Stop() {
    if (stop_) SetEvent(stop_.get());
    if (worker_.joinable()) worker_.join();
    stop_.close();
}

std::vector<int16_t> MixAudio(std::span<const AudioChunk> chunks, int64_t origin,
                              int64_t sampleStart, unsigned count) {
    std::vector<float> mix(static_cast<size_t>(count) * 2);
    for (const auto& chunk : chunks) {
        if (!chunk.rate || !chunk.channels || chunk.samples.empty()) continue;
        const auto frames = static_cast<int64_t>(chunk.samples.size() / chunk.channels);
        const auto start = (chunk.qpc - origin) * 48000 / 10000000 - sampleStart;
        const auto end = start + (frames * 48000 + chunk.rate - 1) / chunk.rate;
        for (auto i = std::max<int64_t>(0, start); i < std::min<int64_t>(count, end); ++i) {
            const double position = (i - start) * (chunk.rate / 48000.0);
            const auto first = std::min(frames - 1, static_cast<int64_t>(position));
            const auto next = std::min(frames - 1, first + 1);
            const auto fraction = static_cast<float>(position - first);
            for (unsigned channel = 0; channel < 2; ++channel) {
                const auto c = std::min(channel, chunk.channels - 1);
                const float left = chunk.samples[static_cast<size_t>(first) * chunk.channels + c];
                const float right = chunk.samples[static_cast<size_t>(next) * chunk.channels + c];
                mix[static_cast<size_t>(i) * 2 + channel] += left + (right - left) * fraction;
            }
        }
    }
    std::vector<int16_t> data(mix.size());
    for (size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<int16_t>(std::lround(std::clamp(mix[i], -1.0f, 1.0f) * 32767.0f));
    }
    return data;
}

}
