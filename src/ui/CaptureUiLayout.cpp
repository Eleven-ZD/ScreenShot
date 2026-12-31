#include "ui/CaptureUiLayout.h"
#include "ui/CaptureUiStyle.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace screenshot {

bool ToolbarLayout::SameControls(const ToolbarLayout& other) const noexcept {
    return direct == other.direct && overflow == other.overflow && more == other.more && grip == other.grip &&
           parameters == other.parameters && dividers == other.dividers;
}
namespace {

/// Fit a panel at the closest valid top-left point in the monitor work area.
RectPx Fit(RectPx work, PointPx position, PointPx size) noexcept {
    const int x = std::clamp(position.x, work.left, work.right - size.x);
    const int y = std::clamp(position.y, work.top, work.bottom - size.y);
    return {x, y, x + size.x, y + size.y};
}

}

ToolbarLayout ArrangeToolbar(RectPx work, RectPx selection, unsigned dpi,
                            std::span<const ToolbarItemSpec> actions, int parameterWidthDip, int gripWidthDip) {
    ToolbarLayout layout;
    if (work.Empty() || selection.Empty() || actions.empty()) return layout;
    using namespace capture_ui;
    const int padding = std::min(ToPixels(5, dpi), (std::min(work.Width(), work.Height()) - 1) / 2);
    const int spacing = ToPixels(2, dpi);
    const int groupSpacing = ToPixels(8, dpi);
    const int height = std::min(ToPixels(ButtonSize, dpi), work.Height() - 2 * padding);
    const int moreWidth = std::min(ToPixels(ButtonSize, dpi), work.Width() - 2 * padding);
    const int grip = ToPixels(gripWidthDip, dpi);
    const bool showGrip = grip > 0 && work.Width() >= grip + moreWidth + 2 * padding;
    std::vector<int> priorities;
    std::vector<int> widths;
    priorities.reserve(actions.size());
    widths.reserve(actions.size());
    for (const auto& item : actions) {
        priorities.push_back(item.priority);
        widths.push_back(item.widthDip);
    }

    // Use the same packing logic for measurement and final placement.
    const auto pack = [&](bool place) {
        int x = padding;
        if (showGrip) {
            if (place) layout.grip = {padding, padding, padding + grip, padding + height};
            x += grip;
        }
        int group = -1;
        bool overflow = false;
        for (size_t i = 0; i < actions.size(); ++i) {
            const auto& item = actions[i];
            if (!priorities[i]) {
                overflow = true;
                if (place) layout.overflow.push_back(item.action);
                continue;
            }
            if (group >= 0) {
                if (place && group != item.group) layout.dividers.push_back(x + groupSpacing / 2);
                x += group == item.group ? spacing : groupSpacing;
            }
            group = item.group;
            const int width = ToPixels(widths[i], dpi);
            if (place) layout.direct.push_back({item.action, {x, padding, x + width, padding + height}});
            x += width;
        }
        if (overflow) {
            if (group >= 0) {
                if (place) layout.dividers.push_back(x + groupSpacing / 2);
                x += groupSpacing;
            }
            if (place) layout.more = {x, padding, x + moreWidth, padding + height};
            x += moreWidth;
        }
        return x + padding;
    };
    while (pack(false) > work.Width()) {
        const auto lowest = std::min_element(priorities.begin(), priorities.end(), [](int a, int b) {
            if (!a || !b) return a > b;
            return a < b;
        });
        if (lowest == priorities.end() || !*lowest) break;
        const auto index = static_cast<size_t>(lowest - priorities.begin());
        const int compactWidth = actions[index].compactWidthDip;
        if (compactWidth > 0 && compactWidth < widths[index]) widths[index] = compactWidth;
        else *lowest = 0;
    }
    int width = pack(true);
    int totalHeight = height + 2 * padding;
    const int parameterWidth = ToPixels(parameterWidthDip, dpi);
    const int parameterHeight = ToPixels(ParameterRowHeight, dpi);
    const int parameterTop = totalHeight + ToPixels(ParameterRowGap, dpi);
    if (parameterWidth > 0 && parameterWidth + 2 * padding <= work.Width() &&
        parameterTop + parameterHeight + padding <= work.Height()) {
        width = std::max(width, parameterWidth + 2 * padding);
        totalHeight = parameterTop + parameterHeight + padding;
        layout.parameters = {padding, parameterTop, padding + parameterWidth, parameterTop + parameterHeight};
    }
    layout.window = PlaceToolbar(work, selection, {width, totalHeight}, dpi);
    return layout;
}

RectPx PlaceToolbar(RectPx work, RectPx selection, PointPx size, unsigned dpi) noexcept {
    if (work.Empty() || selection.Empty() || size.x <= 0 || size.y <= 0 ||
        size.x > work.Width() || size.y > work.Height()) return {};
    const int gap = capture_ui::ToPixels(capture_ui::PanelGap, dpi);
    const int below = selection.bottom + gap;
    const int above = selection.top - gap - size.y;
    int x = selection.right - size.x;
    int y = below;
    if (below + size.y > work.bottom) {
        y = above;
        if (above < work.top) {
            // Keep the toolbar clear of the corner handles when it must sit inside the crop.
            y = std::min(selection.bottom, work.bottom) - size.y - gap;
            if (selection.right + gap + size.x <= work.right) x = selection.right + gap;
            else if (selection.left - gap - size.x >= work.left) x = selection.left - gap - size.x;
            else x -= gap;
        }
    }
    return Fit(work, {x, y}, size);
}

RectPx PlaceQuickActions(RectPx work, RectPx crop, PointPx size, RectPx toolbar, unsigned dpi) noexcept {
    if (work.Empty() || crop.Empty() || size.x <= 0 || size.y <= 0 ||
        size.x > work.Width() || size.y > work.Height()) return {};
    const int gap = capture_ui::ToPixels(capture_ui::PanelGap, dpi);
    for (int y : {crop.top - size.y - gap, std::max(crop.top, work.top) + gap, crop.bottom + gap}) {
        if (y < work.top || y + size.y > work.bottom) continue;
        const auto position = Fit(work, {crop.right - size.x, y}, size);
        if (Intersect(position, toolbar).Empty()) return position;
    }
    return {};
}

RectPx PlaceToolOptions(RectPx work, RectPx crop, PointPx size, RectPx toolbar, RectPx quick, unsigned dpi) noexcept {
    if (work.Empty() || toolbar.Empty() || size.x <= 0 || size.y <= 0 ||
        size.x > work.Width() || size.y > work.Height()) return {};
    const int gap = capture_ui::ToPixels(4, dpi);
    const int below = toolbar.bottom + gap;
    const int above = toolbar.top - size.y - gap;
    const bool toolbarAbove = toolbar.bottom <= crop.top;
    RectPx fallback;
    for (int y : {toolbarAbove ? above : below, toolbarAbove ? below : above}) {
        if (y < work.top || y + size.y > work.bottom) continue;
        const auto position = Fit(work, {toolbar.left, y}, size);
        if (!Intersect(position, quick).Empty()) continue;
        if (Intersect(position, crop).Empty()) return position;
        if (fallback.Empty()) fallback = position;
    }
    return fallback;
}

OverlayPanelLayout ArrangeOverlayPanels(RectPx work, RectPx selection, PointPx cursor,
                                        PointPx infoSize, PointPx magnifierSize,
                                        std::optional<RectPx> toolbar, unsigned dpi, std::span<const RectPx> auxiliary) {
    OverlayPanelLayout layout;
    if (work.Empty()) return layout;
    const int gap = capture_ui::ToPixels(capture_ui::PanelGap, dpi);
    const auto available = [&](RectPx rect) {
        return !rect.Contains(cursor) && (!toolbar || Intersect(rect, *toolbar).Empty()) &&
            std::ranges::none_of(auxiliary, [&](RectPx panel) { return !Intersect(rect, panel).Empty(); });
    };
    if (!selection.Empty() && infoSize.x > 0 && infoSize.y > 0 && infoSize.y <= work.Height()) {
        infoSize.x = std::min(infoSize.x, work.Width());
        const std::array<PointPx, 7> positions{{
            {selection.left, selection.top - infoSize.y - gap},
            {selection.left + gap, selection.top + gap},
            {selection.right - infoSize.x - gap, selection.top + gap},
            {selection.left + gap, selection.bottom - infoSize.y - gap},
            {selection.left, selection.bottom + gap},
            {work.left + gap, work.top + gap},
            {work.right - infoSize.x - gap, work.bottom - infoSize.y - gap}
        }};
        for (auto position : positions) {
            if (position.y < work.top || position.y + infoSize.y > work.bottom) continue;
            const auto rect = Fit(work, position, infoSize);
            if (!available(rect)) continue;
            layout.info = rect;
            break;
        }
    }
    if (magnifierSize.x > 0 && magnifierSize.y > 0 &&
        magnifierSize.x <= work.Width() && magnifierSize.y <= work.Height()) {
        const int offset = 2 * gap;
        const int left = cursor.x - offset - magnifierSize.x;
        const int right = cursor.x + offset;
        const int above = cursor.y - offset - magnifierSize.y;
        const int below = cursor.y + offset;
        const std::array<PointPx, 4> positions{{{right, below}, {left, below}, {right, above}, {left, above}}};
        const auto fits = [&](RectPx rect) {
            return available(rect) && Intersect(rect, layout.info).Empty();
        };
        for (auto position : positions) {
            const auto rect = Fit(work, position, magnifierSize);
            if (fits(rect)) {
                layout.magnifier = rect;
                return layout;
            }
        }

        // A popup near an edge can block all four pointer offsets. Try the open sides
        // of each obstacle and choose the valid placement nearest the pointer.
        std::array<int, 8> xs{left, right, work.left, work.right - magnifierSize.x};
        std::array<int, 8> ys{above, below, work.top, work.bottom - magnifierSize.y};
        size_t count = 4;
        for (const auto obstacle : {layout.info, toolbar.value_or(RectPx{})}) {
            if (obstacle.Empty()) continue;
            xs[count] = obstacle.left - gap - magnifierSize.x;
            ys[count++] = obstacle.top - gap - magnifierSize.y;
            xs[count] = obstacle.right + gap;
            ys[count++] = obstacle.bottom + gap;
        }
        long long nearest = std::numeric_limits<long long>::max();
        for (int y : std::span(ys).first(count)) {
            for (int x : std::span(xs).first(count)) {
                const auto rect = Fit(work, {x, y}, magnifierSize);
                if (!fits(rect)) continue;
                const auto dx = static_cast<long long>(cursor.x) - std::clamp(cursor.x, rect.left, rect.right);
                const auto dy = static_cast<long long>(cursor.y) - std::clamp(cursor.y, rect.top, rect.bottom);
                const auto distance = dx * dx + dy * dy;
                if (distance >= nearest) continue;
                nearest = distance;
                layout.magnifier = rect;
            }
        }
    }
    return layout;
}

unsigned HitResizeEdges(RectPx crop, PointPx point, unsigned dpi, float viewScale) noexcept {
    if (crop.Empty() || viewScale <= 0) return 0;
    const float reach = capture_ui::ToPixels(capture_ui::ResizeReach, dpi) / viewScale;
    const auto left = static_cast<float>(std::abs(point.x - crop.left));
    const auto right = static_cast<float>(std::abs(point.x - crop.right));
    const auto top = static_cast<float>(std::abs(point.y - crop.top));
    const auto bottom = static_cast<float>(std::abs(point.y - crop.bottom));
    unsigned edges{};
    if (point.y >= crop.top - reach && point.y <= crop.bottom + reach && std::min(left, right) <= reach) {
        edges |= left <= right ? ResizeLeft : ResizeRight;
    }
    if (point.x >= crop.left - reach && point.x <= crop.right + reach && std::min(top, bottom) <= reach) {
        edges |= top <= bottom ? ResizeTop : ResizeBottom;
    }
    return edges;
}

}
