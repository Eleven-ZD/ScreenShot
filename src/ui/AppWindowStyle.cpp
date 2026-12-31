#include "ui/AppWindowStyle.h"
#include "ui/CaptureUiStyle.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cwchar>
#include <iterator>

namespace screenshot {
namespace {

using namespace capture_ui;

constexpr wchar_t StyleProperty[] = L"ScreenshotTool.AppWindowStyle";

COLORREF Rgb(unsigned color) {
    return RGB((color >> 16) & 255, (color >> 8) & 255, color & 255);
}

bool IsEdit(HWND control) {
    wchar_t name[12]{};
    GetClassNameW(control, name, static_cast<int>(std::size(name)));
    return _wcsicmp(name, L"Edit") == 0;
}

/// Fill with a stock brush so button hover paints need no new GDI objects.
void Fill(HDC dc, const RECT& rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

/// Keep the window inside the target monitor work area.
RECT FitWindow(RECT bounds, HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return bounds;
    const auto area = info.rcWork;
    const LONG width = std::min(bounds.right - bounds.left, area.right - area.left);
    const LONG height = std::min(bounds.bottom - bounds.top, area.bottom - area.top);
    const LONG left = std::clamp(bounds.left, area.left, area.right - width);
    const LONG top = std::clamp(bounds.top, area.top, area.bottom - height);
    return {left, top, left + width, top + height};
}

/// Repaint owner-drawn buttons when native pointer or focus state changes.
LRESULT CALLBACK ButtonProc(HWND control, UINT message, WPARAM wParam, LPARAM lParam,
                            UINT_PTR id, DWORD_PTR tracking) {
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(control, ButtonProc, id);
        return DefSubclassProc(control, message, wParam, lParam);
    }
    // Preserve owner-draw when the dialog manager changes the default button.
    if (message == BM_SETSTYLE && (wParam & BS_TYPEMASK) != BS_OWNERDRAW) {
        if (lParam) InvalidateRect(control, nullptr, FALSE);
        return 0;
    }
    if (message == WM_MOUSEMOVE && !tracking) {
        TRACKMOUSEEVENT request{sizeof(request), TME_LEAVE, control, 0};
        if (TrackMouseEvent(&request)) SetWindowSubclass(control, ButtonProc, id, 1);
        InvalidateRect(control, nullptr, FALSE);
    } else if (message == WM_MOUSELEAVE) {
        SetWindowSubclass(control, ButtonProc, id, 0);
        InvalidateRect(control, nullptr, FALSE);
    } else if (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE) {
        InvalidateRect(control, nullptr, FALSE);
    }
    return DefSubclassProc(control, message, wParam, lParam);
}

}

RectPx AppWindowBounds(PointPx clientDip, DWORD style, DWORD exStyle) {
    POINT cursor{};
    GetCursorPos(&cursor);
    const auto monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    UINT dpi = 96, vertical = 96;
    if (!monitor || FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &vertical))) dpi = GetDpiForSystem();
    RECT bounds{0, 0, ToPixels(clientDip.x, dpi), ToPixels(clientDip.y, dpi)};
    AdjustWindowRectExForDpi(&bounds, style, FALSE, exStyle, dpi);

    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(monitor, &info)) {
        const auto width = bounds.right - bounds.left;
        const auto height = bounds.bottom - bounds.top;
        const auto work = info.rcWork;
        const LONG x = work.left + (work.right - work.left - width) / 2;
        const LONG y = work.top + (work.bottom - work.top - height) / 2;
        bounds = FitWindow({x, y, x + width, y + height}, monitor);
    }
    return {bounds.left, bounds.top, bounds.right, bounds.bottom};
}

bool DispatchAppWindowKey(MSG& message) {
    if (!message.hwnd || message.message < WM_KEYFIRST || message.message > WM_KEYLAST) return false;
    const auto root = GetAncestor(message.hwnd, GA_ROOT);
    if (!root || !GetPropW(root, StyleProperty)) return false;
    if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE &&
        !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000)) {
        if (!(static_cast<ULONG_PTR>(message.lParam) & (1u << 30))) PostMessageW(root, WM_CLOSE, 0, 0);
        return true;
    }
    if (message.message == WM_KEYDOWN && message.wParam == VK_TAB &&
        !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000)) {
        if (const auto next = GetNextDlgTabItem(root, GetFocus(), (GetKeyState(VK_SHIFT) & 0x8000) != 0)) {
            SetFocus(next);
        }
        return true;
    }
    return IsDialogMessageW(root, &message) != FALSE;
}

AppWindowStyle::~AppWindowStyle() {
    if (font_) DeleteObject(font_);
    if (panelBrush_) DeleteObject(panelBrush_);
    if (fieldBrush_) DeleteObject(fieldBrush_);
}

void AppWindowStyle::Attach(HWND window, UINT defaultButton, std::optional<unsigned> captionColor) {
    window_ = window;
    defaultButton_ = defaultButton;
    captionColor_ = captionColor;
    dpi_ = GetDpiForWindow(window_);
    if (!dpi_) dpi_ = 96;
    SetPropW(window_, StyleProperty, this);
    RefreshColors();
    RefreshFont();
}

int AppWindowStyle::Px(int dip) const noexcept {
    return ToPixels(dip, dpi_);
}

HWND AppWindowStyle::Control(const wchar_t* type, const wchar_t* text, DWORD flags, UINT id) const {
    const auto control = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | flags, 0, 0, 0, 0, window_,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
        reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(window_, GWLP_HINSTANCE)), nullptr);
    if (control) ApplyFont(control);
    return control;
}

HWND AppWindowStyle::Button(const wchar_t* label, UINT id) const {
    const auto button = Control(L"BUTTON", label, BS_OWNERDRAW | WS_TABSTOP, id);
    if (button) SetWindowSubclass(button, ButtonProc, 1, 0);
    return button;
}

void AppWindowStyle::ApplyDpi(UINT dpi, RECT suggested) {
    dpi_ = dpi ? dpi : 96;
    RefreshFont();
    const auto bounds = FitWindow(suggested, MonitorFromRect(&suggested, MONITOR_DEFAULTTONEAREST));
    SetWindowPos(window_, nullptr, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
}

void AppWindowStyle::SetMinimumSize(MINMAXINFO& info, PointPx clientDip) const {
    if (!window_) return;
    const auto flags = static_cast<DWORD>(GetWindowLongPtrW(window_, GWL_STYLE));
    const auto exFlags = static_cast<DWORD>(GetWindowLongPtrW(window_, GWL_EXSTYLE));
    RECT bounds{0, 0, Px(clientDip.x), Px(clientDip.y)};
    AdjustWindowRectExForDpi(&bounds, flags, FALSE, exFlags, dpi_);
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor)) {
        info.ptMinTrackSize.x = std::min(bounds.right - bounds.left, monitor.rcWork.right - monitor.rcWork.left);
        info.ptMinTrackSize.y = std::min(bounds.bottom - bounds.top, monitor.rcWork.bottom - monitor.rcWork.top);
    }
}

/// Rebuild cached brushes and use supported DWM attributes for the caption.
void AppWindowStyle::RefreshColors() {
    HIGHCONTRASTW mode{sizeof(mode)};
    highContrast_ = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(mode), &mode, 0) &&
        (mode.dwFlags & HCF_HIGHCONTRASTON);
    if (panelBrush_) DeleteObject(panelBrush_);
    if (fieldBrush_) DeleteObject(fieldBrush_);
    panelBrush_ = CreateSolidBrush(highContrast_ ? GetSysColor(COLOR_WINDOW) : Rgb(Panel));
    fieldBrush_ = CreateSolidBrush(highContrast_ ? GetSysColor(COLOR_WINDOW) : Rgb(Field));

    const BOOL dark = !highContrast_;
    const COLORREF caption = dark ? Rgb(captionColor_.value_or(Panel)) : DWMWA_COLOR_DEFAULT;
    const COLORREF text = dark ? Rgb(Text) : DWMWA_COLOR_DEFAULT;
    DwmSetWindowAttribute(window_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(window_, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
    DwmSetWindowAttribute(window_, DWMWA_TEXT_COLOR, &text, sizeof(text));
}

/// Scale child fonts before releasing the previously selected font.
void AppWindowStyle::RefreshFont() {
    const auto font = CreateFontW(-Px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, CaptureFont);
    if (!font) return;
    const auto old = font_;
    font_ = font;
    EnumChildWindows(window_, [](HWND control, LPARAM reference) -> BOOL {
        reinterpret_cast<AppWindowStyle*>(reference)->ApplyFont(control);
        return TRUE;
    }, reinterpret_cast<LPARAM>(this));
    if (old) DeleteObject(old);
}

void AppWindowStyle::ApplyFont(HWND control) const {
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font_ ? font_ : GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    if (IsEdit(control)) SendMessageW(control, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(Px(8), Px(8)));
}

/// Paint a dark field for the native hotkey control without replacing its key capture.
void AppWindowStyle::DrawHotkey(HWND field, HDC dc, const wchar_t* label) const {
    RECT rect{};
    GetClientRect(field, &rect);
    const int saved = SaveDC(dc);
    if (!saved) return;
    Fill(dc, rect, Rgb(Panel));
    const bool focused = GetFocus() == field;
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, Rgb(focused ? Active : Field));
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, Px(12), Px(12));
    SelectObject(dc, font_ ? font_ : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, Rgb(Text));
    rect.left += Px(8);
    rect.right -= Px(6);
    DrawTextW(dc, label, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    RestoreDC(dc, saved);
}

void AppWindowStyle::DrawNavigationButton(const DRAWITEMSTRUCT& item, bool selected) const {
    DrawButton(item, ButtonKind::Navigation, selected);
}

void AppWindowStyle::DrawChoiceButton(const DRAWITEMSTRUCT& item) const {
    DrawButton(item, ButtonKind::Choice);
}

/// Paint primary, secondary, disabled and keyboard-focus button states.
void AppWindowStyle::DrawButton(const DRAWITEMSTRUCT& item, ButtonKind kind, bool selected) const {
    const HDC dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    auto rect = item.rcItem;
    SelectObject(dc, font_ ? font_ : GetStockObject(DEFAULT_GUI_FONT));
    POINT pointer{};
    GetCursorPos(&pointer);
    const bool enabled = !(item.itemState & ODS_DISABLED);
    const bool hover = enabled && WindowFromPoint(pointer) == item.hwndItem;
    const bool pressed = enabled && (item.itemState & ODS_SELECTED);
    const bool navigation = kind == ButtonKind::Navigation;
    const bool choice = kind == ButtonKind::Choice;
    const bool primary = item.CtlID == defaultButton_;
    const bool focused = enabled && (item.itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS;
    auto fill = primary && enabled ? pressed ? AccentPressed : hover ? AccentHover : Accent
        : pressed ? Pressed : hover ? Hover : Field;
    if (navigation) fill = selected ? Active : pressed ? Pressed : hover ? Hover : Shade;
    if (focused && !pressed) fill = primary ? AccentHover : Pressed;
    const auto ink = !enabled ? Disabled : primary ? Shade : selected ? AccentHover : Text;
    COLORREF background = Rgb(fill);
    COLORREF foreground = Rgb(ink);
    if (highContrast_) {
        const bool highlighted = enabled && (primary || selected || pressed || focused);
        background = GetSysColor(highlighted ? COLOR_HIGHLIGHT : COLOR_BTNFACE);
        foreground = GetSysColor(!enabled ? COLOR_GRAYTEXT : highlighted ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT);
    }
    Fill(dc, rect, highContrast_ ? GetSysColor(COLOR_WINDOW) : Rgb(navigation ? Shade : Panel));
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, background);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, Px(navigation ? 14 : 12), Px(navigation ? 14 : 12));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, foreground);
    wchar_t label[128]{};
    GetWindowTextW(item.hwndItem, label, static_cast<int>(std::size(label)));
    auto labelRect = rect;
    if (navigation || choice) {
        labelRect.left += Px(12);
        labelRect.right -= Px(choice ? 28 : 6);
    }
    DrawTextW(dc, label, -1, &labelRect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS |
              (navigation || choice ? DT_LEFT : DT_CENTER));
    if (choice) {
        RECT arrow{rect.right - Px(25), rect.top, rect.right - Px(5), rect.bottom};
        if (!highContrast_) SetTextColor(dc, Rgb(enabled ? Muted : Disabled));
        DrawTextW(dc, L"▾", 1, &arrow, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    RestoreDC(dc, saved);
}

std::optional<LRESULT> AppWindowStyle::Handle(UINT message, WPARAM wParam, LPARAM lParam) {
    if (!window_) return std::nullopt;
    switch (message) {
    case WM_ERASEBKGND: {
        RECT rect{};
        GetClientRect(window_, &rect);
        const auto brush = panelBrush_ ? panelBrush_ : GetSysColorBrush(COLOR_WINDOW);
        FillRect(reinterpret_cast<HDC>(wParam), &rect, brush);
        return TRUE;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT: {
        const HDC dc = reinterpret_cast<HDC>(wParam);
        const bool edit = message == WM_CTLCOLOREDIT || IsEdit(reinterpret_cast<HWND>(lParam));
        SetTextColor(dc, highContrast_ ? GetSysColor(COLOR_WINDOWTEXT) : Rgb(edit ? Text : Muted));
        SetBkColor(dc, highContrast_ ? GetSysColor(COLOR_WINDOW) : Rgb(edit ? Field : Panel));
        const auto brush = edit ? fieldBrush_ : panelBrush_;
        return reinterpret_cast<LRESULT>(brush ? brush : GetSysColorBrush(COLOR_WINDOW));
    }
    case WM_DRAWITEM:
        if (const auto item = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam); item && item->CtlType == ODT_BUTTON) {
            DrawButton(*item);
            return TRUE;
        }
        break;
    case DM_GETDEFID:
        return MAKELRESULT(defaultButton_, defaultButton_ ? DC_HASDEFID : 0);
    case DM_SETDEFID:
        return TRUE;
    case WM_SETTINGCHANGE:
    case WM_SYSCOLORCHANGE:
        RefreshColors();
        RedrawWindow(window_, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
        break;
    case WM_NCDESTROY:
        RemovePropW(window_, StyleProperty);
        window_ = nullptr;
        break;
    }
    return std::nullopt;
}

}
