#pragma once

#include "recording/Mp4Writer.h"
#include "recording/WasapiCapture.h"

#include <atomic>
#include <deque>

namespace screenshot {

/// Owns a process-created temporary MP4 until its preview and exports are closed.
struct RecordingArtifact {
    std::shared_ptr<const std::filesystem::path> temporary;
    bool hardware{};
    bool incomplete{};
    int64_t duration{};
    const std::filesystem::path& Path() const { return *temporary; }
};

/// Maintains a bounded recording timeline independently of monitor refresh rate.
class RecordingSession {
public:
    explicit RecordingSession(RecordingOptions options);
    HRESULT Receive(CpuImage pixels, int64_t timestamp);
    HRESULT Pump(int64_t now);
    void SetPaused(bool paused, int64_t now);
    void SetMuted(bool muted) noexcept { muted_ = muted; }
    bool Paused() const noexcept { return pausedAt_ != 0; }
    Result<RecordingArtifact> Stop(int64_t now);
    ~RecordingSession();

private:
    void StartAudio();
    HRESULT WriteAudioThrough(int64_t videoTime);
    void AddAudio(AudioChunk chunk);
    int64_t ActiveTime(int64_t now) const noexcept;
    RecordingOptions options_;
    RecordingClock clock_;
    Mp4Writer writer_;
    std::shared_ptr<const std::filesystem::path> file_;
    std::vector<std::byte> lastFrame_;
    WasapiCapture loopback_;
    WasapiCapture microphone_;
    std::mutex audioLock_;
    std::deque<AudioChunk> audio_;
    int64_t origin_{};
    int64_t pausedAt_{};
    int64_t pausedDuration_{};
    uint64_t videoFrame_{};
    int64_t audioFrame_{};
    HRESULT failure_{S_OK};
    bool audioLost_{};
    std::atomic_bool muted_{};
    bool stopping_{};
};

int64_t MediaClockNow() noexcept;

}
