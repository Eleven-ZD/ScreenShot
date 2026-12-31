#pragma once

#include "core/Geometry.h"

#include <optional>

namespace screenshot {

enum class EditorAction;

struct ToolbarItemSpec {
    EditorAction action;
    int widthDip;
    int group;
    int priority;  // Zero places the action in the menu at any width.
    int compactWidthDip{};  // Optional icon-only width before moving the action to the menu.
};

struct ToolbarItemPlacement {
    EditorAction action;
    RectPx bounds;
    bool operator==(const ToolbarItemPlacement&) const = default;
};

struct ToolbarLayout {
    RectPx window;
    std::vector<ToolbarItemPlacement> direct;
    std::vector<EditorAction> overflow;
    RectPx more;
    RectPx grip;
    RectPx parameters;
    std::vector<int> dividers;

    /// Compare client geometry independently of the toolbar's screen position.
    bool SameControls(const ToolbarLayout& other) const noexcept;
};

struct OverlayPanelLayout {
    RectPx info;
    RectPx magnifier;
};

enum ResizeEdge : unsigned { ResizeLeft = 1, ResizeTop = 2, ResizeRight = 4, ResizeBottom = 8 };

/// Anchor an already measured toolbar to the selection in screen pixels.
RectPx PlaceToolbar(RectPx workArea, RectPx selectionScreen, PointPx size, unsigned dpi) noexcept;
/// Position the toolbar in screen pixels and its buttons in client pixels.
ToolbarLayout ArrangeToolbar(RectPx workArea, RectPx selectionScreen, unsigned dpi,
                            std::span<const ToolbarItemSpec> actions, int parameterWidthDip = 0, int gripWidthDip = 0);
/// Place quick actions above the crop and tool settings alongside the main toolbar.
RectPx PlaceQuickActions(RectPx work, RectPx crop, PointPx size, RectPx toolbar, unsigned dpi) noexcept;
RectPx PlaceToolOptions(RectPx work, RectPx crop, PointPx size, RectPx toolbar, RectPx quick, unsigned dpi) noexcept;
/// Find screen rectangles for the metadata and cursor preview without covering the toolbar.
OverlayPanelLayout ArrangeOverlayPanels(RectPx workArea, RectPx selectionScreen, PointPx cursorScreen,
                                        PointPx infoSize, PointPx magnifierSize,
                                        std::optional<RectPx> toolbarScreen, unsigned dpi,
                                        std::span<const RectPx> auxiliary = {});
/// Identify the nearest crop edges using a display-scaled grab radius.
unsigned HitResizeEdges(RectPx crop, PointPx imagePoint, unsigned dpi, float viewScale) noexcept;

}
