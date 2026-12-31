#include "recording/RecordingSession.h"

#include <algorithm>

namespace screenshot {
namespace {

Result<std::shared_ptr<const std::filesystem::path>> NewRecording() {
    GUID id{};
    const HRESULT result = CoCreateGuid(&id);
    if (FAILED(result)) return Failure{result, L"无法创建录屏临时文件名。"};
    wchar_t name[40]{};
    StringFromGUID2(id, name, static_cast<int>(std::size(name)));
    auto path = std::filesystem::temp_directory_path() / (std::wstring(L"ScreenshotTool-") + name + L".mp4");
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return Failure{LastErrorResult(), L"录屏临时目录不可写。"};
    CloseHandle(file);
    return std::shared_ptr<const std::filesystem::path>(new std::filesystem::path(std::move(path)),
        [](const std::filesystem::path* item) {
            DeleteFileW(item->c_str());
            delete item;
        });
}

}

int64_t MediaClockNow() noexcept {
    LARGE_INTEGER counter{}, frequency{};
    if (!QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&counter)) return 0;
    return counter.QuadPart / frequency.QuadPart * 10000000 +
           counter.QuadPart % frequency.QuadPart * 10000000 / frequency.QuadPart;
}

RecordingSession::RecordingSession(RecordingOptions options) : options_(options) {}
RecordingSession::~RecordingSession() {
    microphone_.Stop();
    loopback_.Stop();
}

void RecordingSession::StartAudio() {
    const auto receive = [this, offset = pausedDuration_](AudioChunk chunk) {
        if (muted_) return;
        chunk.qpc -= offset;
        AddAudio(std::move(chunk));
    };
    const auto failed = [this](HRESULT) { const std::scoped_lock lock(audioLock_); audioLost_ = true; };
    if (options_.loopback) loopback_.Start(true, receive, failed);
    if (options_.microphone) microphone_.Start(false, receive, failed);
}

void RecordingSession::SetPaused(bool paused, int64_t now) {
    if (paused == Paused()) return;
    if (paused) {
        pausedAt_ = now;
        microphone_.Stop();
        loopback_.Stop();
        // Discard any samples that arrived between the pause command and the audio workers stopping.
        const auto cutoff = pausedAt_ - pausedDuration_;
        const std::scoped_lock lock(audioLock_);
        for (auto& chunk : audio_) {
            const auto beforePause = std::max<int64_t>(0, cutoff - chunk.qpc);
            const auto frames = static_cast<size_t>(beforePause * chunk.rate / 10000000);
            chunk.samples.resize(std::min(chunk.samples.size(), frames * chunk.channels));
        }
        std::erase_if(audio_, [](const auto& chunk) { return chunk.samples.empty(); });
    } else {
        pausedDuration_ += std::max<int64_t>(0, now - pausedAt_);
        pausedAt_ = 0;
        if (file_) StartAudio();
    }
}

int64_t RecordingSession::ActiveTime(int64_t now) const noexcept {
    return clock_.RelativeToStart((Paused() ? pausedAt_ : now) - pausedDuration_);
}

void RecordingSession::AddAudio(AudioChunk chunk) {
    const std::scoped_lock lock(audioLock_);
    if (audio_.size() == 128) audio_.pop_front();
    audio_.push_back(std::move(chunk));
}

HRESULT RecordingSession::Receive(CpuImage pixels, int64_t stamp) {
    if (FAILED(failure_) || stopping_) return E_ABORT;
    if (!file_) {
        auto file = NewRecording();
        if (const auto* error = std::get_if<Failure>(&file)) return failure_ = error->code;
        file_ = std::get<std::shared_ptr<const std::filesystem::path>>(std::move(file));
        const auto opened = writer_.Open(*file_, options_);
        if (FAILED(opened)) return failure_ = opened;
        origin_ = stamp ? stamp : MediaClockNow();
        clock_ = RecordingClock(origin_, options_.fps);
        StartAudio();
    }
    auto converted = ToNv12(pixels, options_.size);
    if (converted.empty()) return E_INVALIDARG;
    lastFrame_ = std::move(converted);
    return S_OK;
}

HRESULT RecordingSession::Pump(int64_t now) {
    if (!file_ || lastFrame_.empty() || FAILED(failure_)) return failure_;
    const auto limit = std::max<int64_t>(0, ActiveTime(now));
    for (unsigned count = 0; count < 8; ++count) {
        const auto next = clock_.VideoAt(videoFrame_);
        if (next.time > limit) break;
        const auto wrote = writer_.WriteVideo(lastFrame_, next);
        if (FAILED(wrote)) return failure_ = wrote;
        ++videoFrame_;
    }
    const auto audioTime = clock_.VideoAt(videoFrame_).time;
    if (options_.loopback || options_.microphone) {
        const HRESULT result = WriteAudioThrough(stopping_ ? audioTime : std::max<int64_t>(0, audioTime - 1000000));
        if (FAILED(result)) return failure_ = result;
    }
    return S_OK;
}

HRESULT RecordingSession::WriteAudioThrough(int64_t time) {
    const int64_t target = time * 48000 / 10000000;
    while (audioFrame_ < target) {
        const unsigned count = static_cast<unsigned>(std::min<int64_t>(target - audioFrame_, 960));
        std::vector<AudioChunk> relevant;
        {
            const std::scoped_lock lock(audioLock_);
            const auto first = origin_ + RecordingClock::AudioAt(audioFrame_);
            const auto end = origin_ + RecordingClock::AudioAt(audioFrame_ + count);
            std::erase_if(audio_, [first](const AudioChunk& c) {
                const auto frames = c.samples.size() / c.channels;
                return c.qpc + static_cast<int64_t>(frames * 10000000 / c.rate) <= first;
            });
            for (const auto& chunk : audio_) if (chunk.qpc < end) relevant.push_back(chunk);
        }
        const auto pcm = MixAudio(relevant, origin_, audioFrame_, count);
        const auto start = RecordingClock::AudioAt(audioFrame_);
        const auto result = writer_.WriteAudio(pcm, {start, RecordingClock::AudioAt(audioFrame_ + count) - start});
        if (FAILED(result)) return result;
        audioFrame_ += count;
    }
    return S_OK;
}

Result<RecordingArtifact> RecordingSession::Stop(int64_t now) {
    stopping_ = true;
    microphone_.Stop();
    loopback_.Stop();
    if (!file_ || lastFrame_.empty()) return Failure{FAILED(failure_) ? failure_ : E_FAIL, L"没有取得可保存的录屏画面。"};
    const auto end = ActiveTime(now);
    while (SUCCEEDED(failure_) && clock_.VideoAt(videoFrame_).time <= end) {
        if (FAILED(Pump(now))) break;
    }
    // The ongoing pump leaves a short audio look-ahead; close it even if video is already drained.
    if (SUCCEEDED(failure_) && (options_.loopback || options_.microphone)) {
        const auto audio = WriteAudioThrough(clock_.VideoAt(videoFrame_).time);
        if (FAILED(audio)) failure_ = audio;
    }
    const auto finalized = writer_.Finalize();
    if (FAILED(finalized) || !videoFrame_) return Failure{FAILED(finalized) ? finalized : E_FAIL, L"录屏文件收尾失败。"};
    return RecordingArtifact{file_, writer_.Hardware(), FAILED(failure_) || audioLost_, clock_.VideoAt(videoFrame_).time};
}

}
