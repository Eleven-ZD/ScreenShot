#pragma once

#include "core/Geometry.h"

#include <windows.h>

#include <optional>

namespace screenshot {

/// Place a native window at the center of the monitor under the pointer.
RectPx AppWindowBounds(PointPx clientDip, DWORD style, DWORD exStyle);

/// Route keyboard navigation for windows using the shared controls.
bool DispatchAppWindowKey(MSG& message);

/// Apply shared Win32 fonts, colors and focus states to one modeless window.
class AppWindowStyle {
public:
    ~AppWindowStyle();
    AppWindowStyle() = default;
    AppWindowStyle(const AppWindowStyle&) = delete;
    AppWindowStyle& operator=(const AppWindowStyle&) = delete;

    void Attach(HWND window, UINT defaultButton, std::optional<unsigned> captionColor = {});
    HWND Control(const wchar_t* type, const wchar_t* text, DWORD flags, UINT id) const;
    HWND Button(const wchar_t* label, UINT id) const;
    /// Paint a page-selector button with an independent selected state.
    void DrawNavigationButton(const DRAWITEMSTRUCT& item, bool selected) const;
    void DrawChoiceButton(const DRAWITEMSTRUCT& item) const;
    void ApplyDpi(UINT dpi, RECT suggested);
    void SetMinimumSize(MINMAXINFO& info, PointPx clientDip) const;
    std::optional<LRESULT> Handle(UINT message, WPARAM wParam, LPARAM lParam);
    void DrawHotkey(HWND field, HDC dc, const wchar_t* label) const;

    int Px(int dip) const noexcept;
    bool HighContrast() const noexcept { return highContrast_; }

private:
    enum class ButtonKind { Standard, Navigation, Choice };
    void RefreshColors();
    void RefreshFont();
    void ApplyFont(HWND control) const;
    void DrawButton(const DRAWITEMSTRUCT& item, ButtonKind kind = ButtonKind::Standard, bool selected = false) const;

    HWND window_{};
    UINT dpi_{96};
    UINT defaultButton_{};
    std::optional<unsigned> captionColor_;
    HFONT font_{};
    HBRUSH panelBrush_{};
    HBRUSH fieldBrush_{};
    bool highContrast_{};
};

}
