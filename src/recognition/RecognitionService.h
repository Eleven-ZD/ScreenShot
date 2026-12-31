#pragma once

#include "graphics/ImageTypes.h"

#include <condition_variable>
#include <filesystem>
#include <stop_token>
#include <thread>

namespace screenshot {

enum class RecognitionKind { Text, Qr };

struct RecognitionRequest {
    uint64_t session{};
    uint64_t id{};
    RecognitionKind kind{RecognitionKind::Text};
    CpuImage pixels;
};

struct RecognizedWord {
    std::wstring text;
    RectPx bounds;
    float confidence{};
    unsigned line{};
    int spacesBefore{};
};

struct RecognitionResult {
    uint64_t session{};
    uint64_t id{};
    RecognitionKind kind{};
    std::wstring text;
    std::vector<RecognizedWord> locations;
};

using RecognitionCompletion = std::function<void(Result<RecognitionResult>)>;

/// Decode local pixels synchronously. Used by the worker and by synthetic tests.
Result<RecognitionResult> Recognize(const RecognitionRequest& request, std::stop_token stop,
                                    const std::filesystem::path& modelOverride = {});

/// Runs at most one OCR job and coalesces replacement requests.
class RecognitionService {
public:
    ~RecognitionService();
    void Start(RecognitionRequest request, RecognitionCompletion completion);
    void Cancel(uint64_t session) noexcept;

private:
    struct Job { RecognitionRequest request; RecognitionCompletion completion; };
    void Run();
    std::mutex lock_;
    std::condition_variable ready_;
    std::optional<Job> next_;
    std::thread worker_;
    std::stop_source active_;
    uint64_t session_{};
    bool stopping_{};
};

}
