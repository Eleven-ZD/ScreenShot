#include "ui/PinHistory.h"

#include <utility>

namespace screenshot {
namespace {

size_t Bytes(const PinAsset& asset) noexcept {
    if (!asset.base) return 0;
    size_t result = asset.base->bytes.size();
    for (const auto& annotation : asset.annotations) {
        result += sizeof(Annotation) + annotation->points.size() * sizeof(PointPx) +
                  annotation->text.size() * sizeof(wchar_t);
    }
    return result;
}

}

/// Keep the newest entries within the shared budget for closed and edited pins.
void PinHistory::MakeRoom(size_t required) {
    while (!closed_.empty() && bytes_ > budget_ - required) {
        bytes_ -= Bytes(closed_.front().asset);
        closed_.pop_front();
    }
}

bool PinHistory::CanRememberClosed(const PinWindow& pin) const noexcept {
    const auto bytes = Bytes(pin.Asset());
    const auto reserved = editedPin_.lock().get() == &pin ? 0 : editBytes_;
    return bytes && bytes <= budget_ - reserved;
}

bool PinHistory::Remember(ClosedPin pin) {
    const auto bytes = Bytes(pin.asset);
    if (!bytes || bytes > budget_ - editBytes_) return false;
    MakeRoom(bytes + editBytes_);
    if (closed_.size() >= 10) {
        bytes_ -= Bytes(closed_.front().asset);
        closed_.pop_front();
    }
    bytes_ += bytes;
    closed_.push_back(std::move(pin));
    return true;
}

/// Keep at most one pre-apply snapshot across the active pins.
bool PinHistory::RememberEdit(const std::shared_ptr<PinWindow>& pin) {
    const auto bytes = Bytes(pin->Asset());
    if (!bytes || bytes > budget_) return false;
    if (const auto previous = editedPin_.lock()) previous->SetUndoApplyAvailable(false);
    MakeRoom(bytes);
    previousAsset_ = pin->Asset();
    editedPin_ = pin;
    editBytes_ = bytes;
    pin->SetUndoApplyAvailable(true);
    return true;
}

std::optional<PinAsset> PinHistory::TakeEdit(PinWindow& pin) {
    if (editedPin_.lock().get() != &pin) return std::nullopt;
    pin.SetUndoApplyAvailable(false);
    editedPin_.reset();
    editBytes_ = 0;
    return std::exchange(previousAsset_, std::nullopt);
}

const ClosedPin* PinHistory::Newest() const noexcept {
    return closed_.empty() ? nullptr : &closed_.back();
}

void PinHistory::PopNewest() {
    if (!closed_.empty()) {
        bytes_ -= Bytes(closed_.back().asset);
        closed_.pop_back();
    }
}

}
