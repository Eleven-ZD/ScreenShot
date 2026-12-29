#pragma once

#include "core/Result.h"

#include <winrt/base.h>
#include <functional>
#include <span>
#include <thread>
#include <vector>

namespace screenshot {

struct AudioChunk {
    int64_t qpc{};
    unsigned rate{};
    unsigned channels{};
    std::vector<float> samples;
};

/// Event-driven WASAPI shared-mode capture. Endpoint packets copy before ReleaseBuffer.
class WasapiCapture {
public:
    ~WasapiCapture();
    void Start(bool loopback, std::function<void(AudioChunk)> audio, std::function<void(HRESULT)> failure);
    void Stop();
private:
    winrt::handle stop_;
    std::thread worker_;
};

std::vector<int16_t> MixAudio(std::span<const AudioChunk> chunks, int64_t origin,
                              int64_t sampleStart, unsigned count);

}
