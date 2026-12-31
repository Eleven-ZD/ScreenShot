#include "ui/ContextMenu.h"
#include "editor/AnnotationDocument.h"
#include "ui/CaptureUiStyle.h"
#include "ui/ToolbarIcons.h"

#include <commctrl.h>
#include <shellscalingapi.h>
#include <windowsx.h>

#include <algorithm>

namespace screenshot {
namespace {

using namespace capture_ui;

constexpr unsigned MenuSurface = 0x202B36;
constexpr unsigned MenuHover = 0x2F4357;
constexpr int LabelInset = 36;
constexpr int TrailingInset = 14;
constexpr int ShortcutGap = 18;
constexpr int StrokeSampleWidth = 64;
constexpr int StrokeSampleGap = 12;

COLORREF GdiColor(unsigned color) {
    return RGB((color >> 16) & 255, (color >> 8) & 255, color & 255);
}

/// Convert the popup anchor's monitor scale to physical menu dimensions.
UINT MenuDpi(HWND owner, PointPx anchor) {
    UINT dpi{}, vertical{};
    const auto monitor = MonitorFromPoint({anchor.x, anchor.y}, MONITOR_DEFAULTTONEAREST);
    if (monitor && SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &vertical))) return dpi;
    dpi = GetDpiForWindow(owner);
    return dpi ? dpi : 96;
}

bool HighContrast() {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

bool Separator(const ContextMenuItem& item) {
    return !item.id && item.label.empty() && item.children.empty();
}

struct MenuSession {
    HWND owner;
    UINT dpi;
    HMENU menu{};
    HFONT font{};
    HFONT shortcutFont{};
    HFONT iconFont{};
    HBRUSH background{};
    bool subclassed{};
    std::vector<const ContextMenuItem*> drawnItems;

    ~MenuSession() {
        if (subclassed) RemoveWindowSubclass(owner, Proc, reinterpret_cast<UINT_PTR>(this));
        if (menu) DestroyMenu(menu);
        if (font) DeleteObject(font);
        if (shortcutFont) DeleteObject(shortcutFont);
        if (iconFont) DeleteObject(iconFont);
        if (background) DeleteObject(background);
    }

    int Px(int dip) const { return ToPixels(dip, dpi); }

    /// Install owner-draw for the duration of the popup and use system colors in high contrast.
    void EnableStyle() {
        if (HighContrast()) return;
        NONCLIENTMETRICSW metrics{sizeof(metrics)};
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi)) {
            font = CreateFontIndirectW(&metrics.lfMenuFont);
        }
        if (!font) font = CreateFontW(-Px(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        shortcutFont = CreateFontW(-Px(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        iconFont = CreateToolbarIconFont(Px(16));
        background = CreateSolidBrush(GdiColor(MenuSurface));
        subclassed = font && background && SetWindowSubclass(owner, Proc,
            reinterpret_cast<UINT_PTR>(this), reinterpret_cast<DWORD_PTR>(this));
    }

    /// Populate native menu items and keep labels available to Windows accessibility.
    bool Populate(HMENU popup, std::span<const ContextMenuItem> items) {
        if (subclassed) {
            MENUINFO style{sizeof(style)};
            style.fMask = MIM_BACKGROUND;
            style.hbrBack = background;
            SetMenuInfo(popup, &style);
        }
        for (const auto& item : items) {
            const bool divider = Separator(item);
            HMENU children{};
            if (!item.children.empty()) {
                children = CreatePopupMenu();
                if (!children || !Populate(children, item.children)) {
                    if (children) DestroyMenu(children);
                    return false;
                }
            }
            std::wstring display = item.label;
            if (!subclassed && !item.shortcut.empty()) display += L"\t" + item.shortcut;
            MENUITEMINFOW data{sizeof(data)};
            data.fMask = MIIM_FTYPE | MIIM_ID | MIIM_STATE;
            data.fType = divider ? MFT_SEPARATOR : MFT_STRING;
            data.fState = (item.enabled && !divider ? MFS_ENABLED : MFS_DISABLED) |
                          (item.checked ? MFS_CHECKED : MFS_UNCHECKED);
            data.wID = item.id;
            if (children) {
                data.fMask |= MIIM_SUBMENU;
                data.hSubMenu = children;
            }
            if (subclassed) {
                data.fMask |= MIIM_DATA;
                data.fType |= MFT_OWNERDRAW;
                data.dwItemData = reinterpret_cast<ULONG_PTR>(&item);
                drawnItems.push_back(&item);
            }
            if (!divider) {
                data.fMask |= MIIM_STRING;
                data.dwTypeData = display.data();
            }
            if (!InsertMenuItemW(popup, static_cast<UINT>(GetMenuItemCount(popup)), TRUE, &data)) {
                if (children) DestroyMenu(children);
                return false;
            }
        }
        return true;
    }

    /// Measure labels with the same font and DPI used for drawing.
    void Measure(MEASUREITEMSTRUCT& measure, const ContextMenuItem& item) const {
        if (Separator(item)) {
            measure.itemWidth = 1;
            measure.itemHeight = Px(9);
            return;
        }
        SIZE title{};
        SIZE shortcut{};
        if (const HDC dc = GetDC(owner)) {
            const auto oldFont = SelectObject(dc, font);
            GetTextExtentPoint32W(dc, item.label.data(), static_cast<int>(item.label.size()), &title);
            if (!item.shortcut.empty()) {
                if (shortcutFont) SelectObject(dc, shortcutFont);
                GetTextExtentPoint32W(dc, item.shortcut.data(), static_cast<int>(item.shortcut.size()), &shortcut);
            }
            SelectObject(dc, oldFont);
            ReleaseDC(owner, dc);
        }
        measure.itemHeight = std::max<UINT>(Px(32), std::max(title.cy, shortcut.cy) + Px(10));
        measure.itemWidth = std::max<UINT>(Px(136), title.cx + Px(LabelInset + TrailingInset) +
            (item.shortcut.empty() ? 0 : shortcut.cx + Px(ShortcutGap)) +
            (item.strokeSample ? Px(StrokeSampleWidth + StrokeSampleGap) : item.aspectSample.x ? Px(32) : 0));
    }

    /// Draw a complete row within its native bounds.
    void Draw(const DRAWITEMSTRUCT& draw, const ContextMenuItem& item) const {
        const auto dc = draw.hDC;
        const auto rect = draw.rcItem;
        const int saved = SaveDC(dc);
        if (!saved) return;
        IntersectClipRect(dc, rect.left, rect.top, rect.right, rect.bottom);
        FillRect(dc, &rect, background);
        if (Separator(item)) {
            const int center = (rect.top + rect.bottom) / 2;
            const RECT divider{rect.left + Px(12), center, rect.right - Px(12), center + 1};
            SetDCBrushColor(dc, GdiColor(Border));
            FillRect(dc, &divider, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        } else {
            const bool available = item.enabled && !(draw.itemState & (ODS_DISABLED | ODS_GRAYED));
            const bool selected = available && (draw.itemState & ODS_SELECTED);
            if (selected) {
                SelectObject(dc, GetStockObject(DC_BRUSH));
                SelectObject(dc, GetStockObject(NULL_PEN));
                SetDCBrushColor(dc, GdiColor(MenuHover));
                RoundRect(dc, rect.left + Px(4), rect.top + Px(2), rect.right - Px(4), rect.bottom - Px(2),
                          Px(10), Px(10));
            }
            SetBkMode(dc, TRANSPARENT);
            const auto icon = item.checked ? ToolbarGlyph::Check : item.icon;
            if (icon != ToolbarGlyph{}) {
                RECT image{rect.left + Px(9), rect.top, rect.left + Px(29), rect.bottom};
                SetTextColor(dc, GdiColor(!available ? Disabled : selected || item.checked ? AccentHover : Muted));
                if (!DrawToolbarGlyph(dc, iconFont, icon, image) && item.checked) {
                    SelectObject(dc, font);
                    DrawTextW(dc, L"✓", 1, &image, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
                }
            }
            RECT title{rect.left + Px(LabelInset), rect.top, rect.right - Px(TrailingInset), rect.bottom};
            if (item.strokeSample) {
                const RECT sample{title.right - Px(StrokeSampleWidth), rect.top, title.right, rect.bottom};
                DrawStrokeSample(dc, sample, *item.strokeSample, GdiColor(available ? AccentHover : Disabled), dpi);
                title.right = sample.left - Px(StrokeSampleGap);
            } else if (item.aspectSample.x) {
                const auto ratio = item.aspectSample;
                const int width = MulDiv(Px(22), ratio.x, std::max(ratio.x, ratio.y));
                const int height = MulDiv(Px(22), ratio.y, std::max(ratio.x, ratio.y));
                const int x = title.right - Px(11) - width / 2;
                const int y = (rect.top + rect.bottom - height) / 2;
                SetDCBrushColor(dc, GdiColor(available ? AccentHover : Disabled));
                const RECT sample{x, y, x + width, y + height};
                FrameRect(dc, &sample, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                title.right -= Px(32);
            }
            if (!item.shortcut.empty()) {
                SelectObject(dc, shortcutFont ? shortcutFont : font);
                SIZE size{};
                GetTextExtentPoint32W(dc, item.shortcut.data(), static_cast<int>(item.shortcut.size()), &size);
                RECT keys{title.right - size.cx, title.top, title.right, title.bottom};
                title.right = keys.left - Px(ShortcutGap);
                SetTextColor(dc, GdiColor(available ? Muted : Disabled));
                DrawTextW(dc, item.shortcut.c_str(), -1, &keys, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
            }
            SelectObject(dc, font);
            SetTextColor(dc, GdiColor(available ? Text : Disabled));
            DrawTextW(dc, item.label.c_str(), -1, &title, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
        RestoreDC(dc, saved);
    }

    const ContextMenuItem* Item(UINT type, ULONG_PTR data) const {
        if (type != ODT_MENU) return nullptr;
        const auto item = reinterpret_cast<const ContextMenuItem*>(data);
        return std::ranges::find(drawnItems, item) != drawnItems.end() ? item : nullptr;
    }

    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR ref) {
        auto& session = *reinterpret_cast<MenuSession*>(ref);
        if (message == WM_MEASUREITEM) {
            auto& measure = *reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
            if (const auto item = session.Item(measure.CtlType, measure.itemData)) {
                session.Measure(measure, *item);
                return TRUE;
            }
        }
        if (message == WM_DRAWITEM) {
            const auto& draw = *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (const auto item = session.Item(draw.CtlType, draw.itemData)) {
                session.Draw(draw, *item);
                return TRUE;
            }
        }
        if (message == WM_NCDESTROY) {
            session.subclassed = false;
            RemoveWindowSubclass(window, Proc, id);
        }
        return DefSubclassProc(window, message, wParam, lParam);
    }
};

/// Build the text menu from the native EDIT state and forward the selected command.
LRESULT CALLBACK EditMenuProc(HWND edit, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR) {
    if (message == WM_NCDESTROY) RemoveWindowSubclass(edit, EditMenuProc, id);
    if (message == WM_CHAR && wParam == 1 && (GetKeyState(VK_CONTROL) & 0x8000) &&
        !(GetKeyState(VK_MENU) & 0x8000)) {
        SendMessageW(edit, EM_SETSEL, 0, -1);
        return 0;
    }
    if (message != WM_CONTEXTMENU) return DefSubclassProc(edit, message, wParam, lParam);

    DWORD start{}, end{};
    SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));
    const auto length = static_cast<DWORD>(GetWindowTextLengthW(edit));
    const bool selected = start != end;
    const bool writable = !(GetWindowLongPtrW(edit, GWL_STYLE) & ES_READONLY);
    const bool canUndo = writable && SendMessageW(edit, EM_CANUNDO, 0, 0);
    const bool canPaste = writable && (IsClipboardFormatAvailable(CF_UNICODETEXT) || IsClipboardFormatAvailable(CF_TEXT));
    std::vector<ContextMenuItem> items;
    if (writable) {
        items.emplace_back(EM_UNDO, L"撤销", L"Ctrl+Z", canUndo);
        items.emplace_back();
        items.emplace_back(WM_CUT, L"剪切", L"Ctrl+X", selected);
    }
    items.emplace_back(WM_COPY, L"复制", L"Ctrl+C", selected);
    if (writable) {
        items.emplace_back(WM_PASTE, L"粘贴", L"Ctrl+V", canPaste);
        items.emplace_back(WM_CLEAR, L"删除", L"Delete", selected);
    }
    items.emplace_back();
    items.emplace_back(EM_SETSEL, L"全选", L"Ctrl+A", length != 0 && (!selected || end - start != length));
    const auto command = ShowContextMenu(GetAncestor(edit, GA_ROOT), ContextMenuPoint(edit, lParam), items);
    if (command && IsWindow(edit)) {
        if (command == EM_SETSEL) SendMessageW(edit, EM_SETSEL, 0, -1);
        else SendMessageW(edit, command, 0, 0);
    }
    return 0;
}

}

UINT ShowContextMenu(HWND owner, PointPx anchor, std::span<const ContextMenuItem> items, ContextMenuPlacement placement) {
    static thread_local bool tracking{};
    if (!owner || items.empty() || tracking || GetWindowThreadProcessId(owner, nullptr) != GetCurrentThreadId()) return 0;
    MenuSession session{owner, MenuDpi(owner, anchor)};
    session.menu = CreatePopupMenu();
    if (!session.menu) return 0;
    session.EnableStyle();
    if (!session.Populate(session.menu, items)) return 0;
    TPMPARAMS params{sizeof(params)};
    if (const auto avoid = placement.exclude) params.rcExclude = {avoid->left, avoid->top, avoid->right, avoid->bottom};
    tracking = true;
    const auto command = TrackPopupMenuEx(session.menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | placement.alignment,
        anchor.x, anchor.y, owner, placement.exclude ? &params : nullptr);
    tracking = false;
    return static_cast<UINT>(command);
}

PointPx ContextMenuPoint(HWND window, LPARAM coordinates) noexcept {
    const PointPx point{GET_X_LPARAM(coordinates), GET_Y_LPARAM(coordinates)};
    if (point != PointPx{-1, -1}) return point;
    POINT caret{};
    if (GetFocus() == window && GetCaretPos(&caret) && ClientToScreen(window, &caret)) return {caret.x, caret.y};
    RECT bounds{};
    if (GetWindowRect(window, &bounds)) {
        return {bounds.left + (bounds.right - bounds.left) / 2, bounds.top + (bounds.bottom - bounds.top) / 2};
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    return {cursor.x, cursor.y};
}

void InstallEditContextMenu(HWND edit) noexcept {
    if (edit) SetWindowSubclass(edit, EditMenuProc, 1, 0);
}

void DrawStrokeSample(HDC dc, RECT bounds, StrokePattern pattern, COLORREF color, unsigned dpi) {
    const int weight = ToPixels(2, dpi);
    const int y = (bounds.top + bounds.bottom - weight) / 2;
    const int dash = pattern == StrokePattern::Solid ? static_cast<int>(bounds.right - bounds.left)
        : ToPixels(pattern == StrokePattern::Dash ? 10 : 2, dpi);
    const int gap = ToPixels(pattern == StrokePattern::Dash ? 5 : 4, dpi);
    if (dash <= 0) return;
    const auto old = SetDCBrushColor(dc, color);
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    for (LONG x = bounds.left; x < bounds.right; x += dash + gap) {
        const RECT segment{x, y, std::min<LONG>(x + dash, bounds.right), y + weight};
        FillRect(dc, &segment, brush);
    }
    SetDCBrushColor(dc, old);
}

}
