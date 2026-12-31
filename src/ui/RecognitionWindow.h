#pragma once

#include "recognition/RecognitionService.h"
#include "ui/AppWindowStyle.h"

namespace screenshot {

/// Shows selectable local results. QR payloads are displayed as text.
class RecognitionWindow {
public:
    RecognitionWindow(HINSTANCE instance, HWND owner, std::function<bool(bool)> setCopyPreference)
        : instance_(instance), owner_(owner), setCopyPreference_(std::move(setCopyPreference)) {}
    ~RecognitionWindow();
    void Show(const RecognitionResult& result, bool copyDirectly, std::function<void()> closed = {});

private:
    struct ScrollState {
        int firstLine;
        int lastStartLine;
        int pageLines;
        RectPx thumb;
    };

    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ResultShortcutProc(HWND control, UINT message, WPARAM wParam, LPARAM lParam,
                                                UINT_PTR id, DWORD_PTR data);
    void Layout(HWND window);
    void DrawSurface(HWND window) const;
    void DrawAction(const DRAWITEMSTRUCT& item);
    void DrawPreference(HWND control, HDC dc) const;
    void SetStatus(const wchar_t* text);
    std::optional<ScrollState> ReadScroll() const;
    void InvalidateScroll() const;
    void ScrollTo(const ScrollState& scroll, int line) const;
    void ScrollWheel(int delta);
    void DragScroll(int y);
    void CopyAll();
    void ToggleFormat();
    void ToggleCopyPreference();
    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND text_{};
    AppWindowStyle style_;
    HFONT copyIconFont_{};
    int copyIconSize_{};
    RectPx body_;
    RectPx scrollTrack_;
    int textHeight_{};
    int lineHeight_{};
    int wheelRemainder_{};
    std::optional<int> scrollGrab_;
    std::wstring originalText_;
    std::wstring mergedText_;
    bool merged_{};
    bool copyDirectly_{};
    bool textResult_{};
    std::function<bool(bool)> setCopyPreference_;
    std::function<void()> closed_;
};

}
