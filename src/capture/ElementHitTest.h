#pragma once

#include "capture/DesktopTopology.h"

#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace screenshot {

struct ElementHitRequest {
    uint64_t session{};
    uint64_t sequence{};
    WindowCandidate window;
    PointPx pointer;
};

struct ElementHitResult {
    ElementHitRequest request;
    std::optional<RectPx> bounds;
};

using ElementHitCompletion = std::function<void(ElementHitResult)>;

/// Reject async results after the pointer, target window, or capture session changes.
bool AcceptElementHit(const ElementHitRequest& active, const ElementHitResult& result) noexcept;

/// Looks up UI Automation controls off the capture window's message thread.
class ElementHitTest {
public:
    ~ElementHitTest();
    void Request(ElementHitRequest request, ElementHitCompletion completion);

private:
    void Run();

    struct Job { ElementHitRequest request; ElementHitCompletion completion; };
    std::mutex lock_;
    std::condition_variable ready_;
    std::optional<Job> next_;
    std::thread worker_;
    bool stop_{};
};

}
