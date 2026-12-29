#pragma once

#include "ui/PinWindow.h"

namespace screenshot {

struct ClosedPin {
    PinAsset asset;
    PinViewState view;
};

/// Keeps closed pins for this process only, bounded by count and retained bytes.
class PinHistory {
public:
    explicit PinHistory(size_t byteBudget = 128ull * 1024 * 1024) : budget_(byteBudget) {}
    void Remember(ClosedPin pin);
    const ClosedPin* Newest() const noexcept;
    void PopNewest();

private:
    std::deque<ClosedPin> closed_;
    size_t bytes_{};
    size_t budget_;
};

}
