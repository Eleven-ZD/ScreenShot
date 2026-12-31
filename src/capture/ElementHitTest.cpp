#include "capture/ElementHitTest.h"

#include <ole2.h>
#include <UIAutomation.h>
#include <winrt/base.h>

#include <chrono>

namespace screenshot {
namespace {

using Clock = std::chrono::steady_clock;

std::optional<RectPx> FindControl(IUIAutomation* automation, const ElementHitRequest& request) {
    const auto target = ReadWindowCandidate(request.window.handle);
    if (!target || target->process != request.window.process || !target->bounds.Contains(request.pointer)) return {};
    winrt::com_ptr<IUIAutomationElement> current;
    winrt::com_ptr<IUIAutomationTreeWalker> walker;
    if (FAILED(automation->ElementFromHandle(target->handle, current.put())) || !current ||
        FAILED(automation->get_ControlViewWalker(walker.put())) || !walker) return {};

    const auto deadline = Clock::now() + std::chrono::milliseconds(110);
    std::optional<RectPx> found;
    unsigned visited{};
    for (unsigned depth = 0; depth != 12 && visited < 80 && Clock::now() < deadline; ++depth) {
        winrt::com_ptr<IUIAutomationElement> child;
        if (FAILED(walker->GetFirstChildElement(current.get(), child.put()))) break;
        bool descended = false;
        while (child && visited++ < 80 && Clock::now() < deadline) {
            RECT rect{};
            if (SUCCEEDED(child->get_CurrentBoundingRectangle(&rect))) {
                const auto clipped = Intersect({rect.left, rect.top, rect.right, rect.bottom}, target->bounds);
                if (clipped.Contains(request.pointer)) {
                    found = clipped;
                    current = std::move(child);
                    descended = true;
                    break;
                }
            }
            winrt::com_ptr<IUIAutomationElement> sibling;
            if (FAILED(walker->GetNextSiblingElement(child.get(), sibling.put()))) break;
            child = std::move(sibling);
        }
        if (!descended) break;
    }
    return found;
}

}

bool AcceptElementHit(const ElementHitRequest& active, const ElementHitResult& result) noexcept {
    const auto& candidate = result.request;
    return active.session == candidate.session && active.sequence == candidate.sequence &&
           active.pointer == candidate.pointer && active.window.handle == candidate.window.handle &&
           active.window.process == candidate.window.process;
}

ElementHitTest::~ElementHitTest() {
    {
        const std::scoped_lock lock(lock_);
        stop_ = true;
        next_.reset();
    }
    ready_.notify_one();
    if (worker_.joinable()) worker_.join();
}

void ElementHitTest::Request(ElementHitRequest request, ElementHitCompletion completion) {
    const std::scoped_lock lock(lock_);
    if (!worker_.joinable()) worker_ = std::thread([this] { Run(); });
    next_ = Job{request, std::move(completion)};
    ready_.notify_one();
}

void ElementHitTest::Run() {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    winrt::com_ptr<IUIAutomation> automation;
    if (SUCCEEDED(apartment)) {
        CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(automation.put()));
        if (auto bounded = automation.try_as<IUIAutomation2>()) {
            bounded->put_ConnectionTimeout(80);
            bounded->put_TransactionTimeout(80);
        } else {
            automation = nullptr;
        }
    }
    auto nextLookup = Clock::now();
    for (;;) {
        std::optional<Job> job;
        {
            std::unique_lock lock(lock_);
            ready_.wait(lock, [this] { return stop_ || next_.has_value(); });
            // Keep the newest pointer while throttling, including the last point after movement stops.
            ready_.wait_until(lock, nextLookup, [this] { return stop_; });
            if (stop_) break;
            job.swap(next_);
        }
        nextLookup = Clock::now() + std::chrono::milliseconds(35);
        job->completion({job->request, automation ? FindControl(automation.get(), job->request) : std::nullopt});
    }
    automation = nullptr;
    if (SUCCEEDED(apartment)) CoUninitialize();
}

}
