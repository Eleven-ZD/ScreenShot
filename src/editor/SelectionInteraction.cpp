#include "editor/SelectionInteraction.h"

#include <algorithm>

namespace screenshot {

void SelectionInteraction::Cycle() {
    const auto next = (static_cast<int>(mode_) + 1) % 3;
    Reset(static_cast<SelectionMode>(next));
}

void SelectionInteraction::Reset(SelectionMode mode) {
    mode_ = mode;
    history_.clear();
    path_.clear();
    stroke_.clear();
    windows_.clear();
}

/// Cancel the uncommitted stroke without discarding the previous selection.
bool SelectionInteraction::CancelStroke() noexcept {
    if (stroke_.empty()) return false;
    stroke_.clear();
    return true;
}

/// Revert the latest committed point, contour, or window toggle.
bool SelectionInteraction::Undo() {
    if (CancelStroke()) return true;
    if (history_.empty()) return false;
    path_ = std::move(history_.back().path);
    windows_ = std::move(history_.back().windows);
    history_.pop_back();
    return true;
}

/// Bound the draft history while keeping recent selection gestures reversible.
void SelectionInteraction::Remember() {
    if (history_.size() == 16) history_.pop_front();
    history_.push_back({path_, windows_});
}

void SelectionInteraction::Press(PointPx point) {
    if (mode_ == SelectionMode::Freeform) stroke_ = {point};
}

void SelectionInteraction::Move(PointPx point) {
    if (!stroke_.empty() && stroke_.back() != point && stroke_.size() < 4096) stroke_.push_back(point);
}

void SelectionInteraction::Release(PointPx point, RectPx window) {
    if (mode_ == SelectionMode::Freeform && !stroke_.empty()) {
        const auto start = stroke_.front();
        Move(point);
        const bool dragged = std::ranges::any_of(stroke_, [start](PointPx p) {
            return std::abs(start.x - p.x) > 3 || std::abs(start.y - p.y) > 3;
        });
        if (dragged || path_.size() < 4096) {
            Remember();
            if (dragged) path_ = std::move(stroke_);
            else path_.push_back(point);
        }
        stroke_.clear();
    }
    if (mode_ == SelectionMode::MultiWindow && !window.Empty()) {
        Remember();
        if (!std::erase(windows_, window)) windows_.push_back(window);
    }
}

std::shared_ptr<const SelectionMask> SelectionInteraction::Mask(RectPx bounds) const {
    if (mode_ == SelectionMode::MultiWindow) {
        auto mask = SelectionMask::FromWindows(windows_, bounds);
        if (!mask.Bounds().Empty()) return std::make_shared<const SelectionMask>(std::move(mask));
    }
    if (mode_ == SelectionMode::Freeform) {
        auto candidate = SelectionMask::FromPath(stroke_.size() > 2 ? stroke_ : path_, bounds);
        if (auto* mask = std::get_if<SelectionMask>(&candidate)) {
            return std::make_shared<const SelectionMask>(std::move(*mask));
        }
    }
    return {};
}

}
