#pragma once

#include "editor/AnnotationDocument.h"

namespace screenshot {

enum class EditorAction {
    Select, Rectangle, Ellipse, Arrow, Pen, Highlighter, Text, Number, Mosaic,
    Undo, Redo, Copy, Save, QuickSave, Pin, Recognize, ScanCode, Scroll, Record, Close
};

class AnnotationToolbar {
public:
    AnnotationToolbar(HINSTANCE instance, HWND owner, std::function<void(EditorAction)> action);
    ~AnnotationToolbar();

    /// Place the toolbar in the work area near the selected rectangle.
    void Show(RectPx selection, bool editingPin);
    /// Collect text with a native input control and return it after the editor closes.
    void ShowText(PointPx anchor, std::function<void(std::wstring)> submit);
    void Close() noexcept;
    bool TextOpen() const noexcept { return textWindow_ != nullptr; }

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TextProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND textWindow_{};
    HWND edit_{};
    std::function<void(EditorAction)> action_;
    std::function<void(std::wstring)> submit_;
    bool editingPin_{};
};

}
