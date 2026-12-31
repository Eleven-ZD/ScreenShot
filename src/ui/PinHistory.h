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
    bool CanRememberClosed(const PinWindow& pin) const noexcept;
    bool Remember(ClosedPin pin);
    bool RememberEdit(const std::shared_ptr<PinWindow>& pin);
    std::optional<PinAsset> TakeEdit(PinWindow& pin);
    const ClosedPin* Newest() const noexcept;
    void PopNewest();

private:
    void MakeRoom(size_t required);
    std::deque<ClosedPin> closed_;
    std::weak_ptr<PinWindow> editedPin_;
    std::optional<PinAsset> previousAsset_;
    size_t editBytes_{};
    size_t bytes_{};
    size_t budget_;
};

}
