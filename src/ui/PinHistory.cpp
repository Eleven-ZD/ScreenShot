#include "ui/PinHistory.h"

namespace screenshot {
namespace {

size_t Bytes(const ClosedPin& pin) {
    if (!pin.asset.base) return 0;
    size_t result = pin.asset.base->bytes.size();
    for (const auto& annotation : pin.asset.annotations) {
        result += sizeof(Annotation) + annotation->points.size() * sizeof(PointPx) +
                  annotation->text.size() * sizeof(wchar_t);
    }
    return result;
}

}

void PinHistory::Remember(ClosedPin pin) {
    const auto bytes = Bytes(pin);
    if (!bytes || bytes > budget_) return;
    while (!closed_.empty() && (closed_.size() == 10 || bytes_ + bytes > budget_)) {
        bytes_ -= Bytes(closed_.front());
        closed_.pop_front();
    }
    bytes_ += bytes;
    closed_.push_back(std::move(pin));
}

const ClosedPin* PinHistory::Newest() const noexcept {
    return closed_.empty() ? nullptr : &closed_.back();
}

void PinHistory::PopNewest() {
    if (!closed_.empty()) {
        bytes_ -= Bytes(closed_.back());
        closed_.pop_back();
    }
}

}
