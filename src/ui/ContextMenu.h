#pragma once

#include "core/Geometry.h"

#include <windows.h>

#include <optional>
#include <string>
#include <utility>

namespace screenshot {

enum class ToolbarGlyph : wchar_t;
enum class StrokePattern;

struct ContextMenuItem {
    ContextMenuItem() = default;  // A default item is a separator.
    ContextMenuItem(UINT command, std::wstring title, std::wstring hint = {}, bool available = true,
                    bool selected = false, ToolbarGlyph glyph = {})
        : id(command), label(std::move(title)), shortcut(std::move(hint)), enabled(available), checked(selected),
          icon(glyph) {}

    UINT id{};
    std::wstring label;
    std::wstring shortcut;
    bool enabled{true};
    bool checked{};
    ToolbarGlyph icon{};
    std::optional<StrokePattern> strokeSample;
    ToolbarGlyph sampleIcon{};
    std::optional<COLORREF> colorSample;
    PointPx aspectSample;
    std::vector<ContextMenuItem> children;
};

struct ContextMenuPlacement {
    UINT alignment{TPM_LEFTALIGN | TPM_TOPALIGN};
    std::optional<RectPx> exclude;
    bool fluentFrame{};
};

/// Show a styled native popup and return the selected command, or zero on dismissal.
UINT ShowContextMenu(HWND owner, PointPx anchor, std::span<const ContextMenuItem> items,
                     ContextMenuPlacement placement = {});

/// Resolve WM_CONTEXTMENU coordinates, including the keyboard invocation sentinel.
PointPx ContextMenuPoint(HWND window, LPARAM coordinates) noexcept;

/// Apply the shared menu to a native EDIT while keeping its text and IME behavior.
void InstallEditContextMenu(HWND edit) noexcept;

void DrawStrokeSample(HDC dc, RECT bounds, StrokePattern pattern, COLORREF color, unsigned dpi);

}
