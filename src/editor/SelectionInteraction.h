#pragma once

#include "editor/SelectionMask.h"
#include <deque>
#include <memory>

namespace screenshot {

enum class SelectionMode { Rectangle, Freeform, MultiWindow };

/// Accumulates gestures before a nonrectangular selection is committed.
class SelectionInteraction {
public:
    void Cycle();
    void Reset(SelectionMode mode = SelectionMode::Rectangle);
    bool CancelStroke() noexcept;
    bool Undo();
    void Press(PointPx point);
    void Move(PointPx point);
    void Release(PointPx point, RectPx window);
    std::shared_ptr<const SelectionMask> Mask(RectPx bounds) const;
    SelectionMode Mode() const noexcept { return mode_; }

private:
    struct Draft {
        std::vector<PointPx> path;
        std::vector<RectPx> windows;
    };
    void Remember();
    std::deque<Draft> history_;
    SelectionMode mode_{SelectionMode::Rectangle};
    std::vector<PointPx> path_;
    std::vector<PointPx> stroke_;
    std::vector<RectPx> windows_;
};

}
