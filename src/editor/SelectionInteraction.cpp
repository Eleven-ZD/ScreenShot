#include "editor/SelectionInteraction.h"

#include <algorithm>

namespace screenshot {

void SelectionInteraction::Cycle() {
    const auto next = (static_cast<int>(mode_) + 1) % 3;
    Reset();
    mode_ = static_cast<SelectionMode>(next);
}

void SelectionInteraction::Reset() {
    mode_ = SelectionMode::Rectangle;
    path_.clear();
    stroke_.clear();
    windows_.clear();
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
        if (dragged) path_ = std::move(stroke_);
        else if (path_.size() < 4096) path_.push_back(point);
        stroke_.clear();
    }
    if (mode_ == SelectionMode::MultiWindow && !window.Empty()) {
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
