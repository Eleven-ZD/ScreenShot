#include "ui/AnnotationToolbar.h"
#include "ui/CaptureUiLayout.h"
#include "ui/CaptureUiStyle.h"

#include <array>
#include <iostream>
#include <string_view>

namespace {
using namespace screenshot;

/// Check placement around the desktop edge at three scale factors.
bool CapturePanelsStayInWorkArea() {
    const RectPx work{-1920, -1040, 0, 0};
    const RectPx crop{-360, -170, -8, -5};
    const PointPx cursor{-8, -6};
    constexpr ToolbarItemSpec actions[]{{EditorAction::Copy, 65, 0, 100},
                                        {EditorAction::Close, 32, 1, 0}};
    for (unsigned dpi : {96u, 144u, 192u}) {
        const auto toolbar = ArrangeToolbar(work, crop, dpi, actions);
        const auto px = [dpi](int dip) { return capture_ui::ToPixels(dip, dpi); };
        const auto panels = ArrangeOverlayPanels(work, crop, cursor, {px(220), px(26)}, {px(142), px(156)},
                                                 toolbar.window, dpi);
        const RectPx tallCrop{work.left + px(12), work.top + px(8), work.right - px(12), work.bottom - px(8)};
        const auto inset = ArrangeToolbar(work, tallCrop, dpi, actions);
        const RectPx resizeTarget{tallCrop.right - px(7), tallCrop.bottom - px(7),
                                  tallCrop.right + px(7), tallCrop.bottom + px(7)};
        if (!Intersect(inset.window, resizeTarget).Empty() || Intersect(inset.window, work) != inset.window) return false;
        const auto topPanel = ArrangeOverlayPanels(work, tallCrop, cursor, {px(220), px(26)}, {}, inset.window, dpi);
        if (topPanel.info.Empty() || topPanel.info.top <= tallCrop.top) return false;
        if (toolbar.window.Empty() || Intersect(work, toolbar.window) != toolbar.window ||
            toolbar.window.bottom > crop.top || panels.info.Empty() || panels.magnifier.Empty() ||
            Intersect(work, panels.info) != panels.info || Intersect(work, panels.magnifier) != panels.magnifier ||
            !Intersect(toolbar.window, panels.info).Empty() || !Intersect(toolbar.window, panels.magnifier).Empty() ||
            !Intersect(panels.info, panels.magnifier).Empty() || panels.magnifier.Contains(cursor)) {
            return false;
        }
    }
    return true;
}

/// Verify each command is reachable exactly once as available width changes.
bool ToolbarOverflowPreservesActions() {
    constexpr ToolbarItemSpec actions[]{
        {EditorAction::Select, 32, 0, 85}, {EditorAction::Rectangle, 32, 0, 70},
        {EditorAction::Undo, 32, 1, 60}, {EditorAction::Copy, 65, 2, 100, 32},
        {EditorAction::Recognize, 32, 3, 0}, {EditorAction::Close, 32, 4, 0}};
    for (int width : {12, 150, 213, 480, 1920}) {
        const RectPx work{-width, -400, 0, 0};
        const auto layout = ArrangeToolbar(work, {-40, -200, -8, -170}, 144, actions);
        std::array<unsigned, static_cast<size_t>(EditorAction::Close) + 1> visits{};
        const RectPx client{0, 0, layout.window.Width(), layout.window.Height()};
        for (const auto& direct : layout.direct) {
            if (direct.bounds.Empty() || Intersect(client, direct.bounds) != direct.bounds ||
                !Intersect(layout.more, direct.bounds).Empty()) return false;
            ++visits[static_cast<size_t>(direct.action)];
        }
        for (auto action : layout.overflow) ++visits[static_cast<size_t>(action)];
        for (const auto& item : actions) {
            if (visits[static_cast<size_t>(item.action)] != 1) return false;
        }
        if (layout.more.Empty() || Intersect(client, layout.more) != layout.more ||
            layout.window.Empty() || Intersect(work, layout.window) != layout.window) return false;
        if (width >= 150 && (layout.direct.empty() || layout.direct.back().action != EditorAction::Copy)) return false;
    }
    return true;
}

/// Verify that the toolbar reserves an independent parameters row only where it fits.
bool ToolbarParameterRowFits() {
    constexpr ToolbarItemSpec actions[]{
        {EditorAction::Pen, 32, 0, 80}, {EditorAction::Copy, 65, 1, 100, 32}, {EditorAction::Close, 32, 2, 0}
    };
    constexpr RectPx work{-700, -450, 0, 0};
    constexpr RectPx crop{-530, -260, -40, -16};
    const auto wide = ArrangeToolbar(work, crop, 144, actions, 272);
    const auto narrow = ArrangeToolbar({-240, -450, 0, 0}, {-200, -250, -40, -16}, 144, actions, 272);
    const RectPx client{0, 0, wide.window.Width(), wide.window.Height()};
    if (wide.parameters.Empty() || Intersect(wide.parameters, client) != wide.parameters ||
        Intersect(wide.window, work) != wide.window || !Intersect(wide.parameters, wide.more).Empty() ||
        !narrow.parameters.Empty() || narrow.more.Empty()) return false;
    for (const auto& item : wide.direct) {
        if (!Intersect(item.bounds, wide.parameters).Empty()) return false;
    }
    return true;
}

/// Moving the toolbar alone must preserve its client controls.
bool ToolbarMovePreservesControls() {
    constexpr ToolbarItemSpec actions[]{
        {EditorAction::Select, 32, 0, 90}, {EditorAction::Pen, 32, 0, 80},
        {EditorAction::Undo, 32, 1, 60}, {EditorAction::Copy, 65, 2, 100, 32},
        {EditorAction::Close, 32, 3, 0}
    };
    constexpr RectPx work{0, 0, 800, 600};
    constexpr RectPx crop{120, 160, 320, 260};
    const auto initial = ArrangeToolbar(work, crop, 96, actions);
    const auto moved = ArrangeToolbar(work, Offset(crop, 60, 80), 96, actions);
    const auto withParameters = ArrangeToolbar(work, crop, 96, actions, 272);
    const auto narrow = ArrangeToolbar({0, 0, 100, 600}, {12, 160, 80, 260}, 96, actions);
    return initial.window != moved.window && initial.SameControls(moved) &&
           !initial.SameControls(withParameters) && !initial.SameControls(narrow);
}

/// Move an already measured toolbar and switch sides when the selection reaches the screen edge.
bool ToolbarTracksSelectionAtDisplayEdges() {
    constexpr ToolbarItemSpec actions[]{
        {EditorAction::Pen, 32, 0, 80}, {EditorAction::Copy, 65, 1, 100, 32},
        {EditorAction::Close, 32, 2, 0}
    };
    constexpr RectPx work{-900, -700, 0, 0};
    constexpr RectPx crop{-750, -560, -430, -400};
    const auto initial = ArrangeToolbar(work, crop, 96, actions);
    const PointPx size{initial.window.Width(), initial.window.Height()};
    const auto moved = PlaceToolbar(work, Offset(crop, 90, 75), size, 96);
    const RectPx edgeCrop{-540, -240, -2, -3};
    const auto flipped = PlaceToolbar(work, edgeCrop, size, 96);
    constexpr RectPx nextWork{0, -100, 800, 400};
    constexpr RectPx nextCrop{100, 190, 680, 397};
    const auto nextMonitor = ArrangeToolbar(nextWork, nextCrop, 144, actions);
    return moved == Offset(initial.window, 90, 75) &&
           PlaceToolbar(work, crop, size, 96) == initial.window &&
           Intersect(flipped, work) == flipped && !flipped.Empty() && flipped.bottom < edgeCrop.top &&
           Intersect(nextMonitor.window, nextWork) == nextMonitor.window && nextMonitor.window.bottom < nextCrop.top &&
           nextMonitor.window.Height() > size.y;
}

/// Verify DPI, view scale and nearest-edge selection in image coordinates.
bool ResizeHitRespectsDpi() {
    constexpr RectPx crop{20, 30, 220, 130};
    return HitResizeEdges(crop, {12, 80}, 96, 1) == 0 &&
        HitResizeEdges(crop, {12, 80}, 144, 1) == ResizeLeft &&
        HitResizeEdges(crop, {12, 80}, 192, 2) == 0 &&
        HitResizeEdges(crop, {15, 25}, 192, 2) == (ResizeLeft | ResizeTop) &&
        HitResizeEdges(Offset(ScaleBounds(crop, 0.5f), -800, 120), {-797, 146}, 96, 1) == ResizeLeft &&
        HitResizeEdges({20, 30, 24, 34}, {24, 34}, 96, 1) == (ResizeRight | ResizeBottom) &&
        HitResizeEdges(crop, {100, 80}, 96, 1) == 0;
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::string_view name = argv[1];
    bool passed{};
    if (name == "CapturePanelsStayInWorkArea") passed = CapturePanelsStayInWorkArea();
    else if (name == "ToolbarOverflowPreservesActions") passed = ToolbarOverflowPreservesActions();
    else if (name == "ResizeHitRespectsDpi") passed = ResizeHitRespectsDpi();
    else if (name == "ToolbarParameterRowFits") passed = ToolbarParameterRowFits();
    else if (name == "ToolbarMovePreservesControls") passed = ToolbarMovePreservesControls();
    else if (name == "ToolbarTracksSelectionAtDisplayEdges") passed = ToolbarTracksSelectionAtDisplayEdges();
    else return 2;
    if (!passed) std::cerr << name << " failed\n";
    return passed ? 0 : 1;
}
