#pragma once

#include "recognition/RecognitionService.h"
#include "ui/AppWindowStyle.h"

namespace screenshot {

/// Shows selectable local results. QR payloads are displayed as text.
class RecognitionWindow {
public:
    RecognitionWindow(HINSTANCE instance, HWND owner) : instance_(instance), owner_(owner) {}
    ~RecognitionWindow();
    void Show(const RecognitionResult& result, std::function<void()> closed = {});

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ResultShortcutProc(HWND control, UINT message, WPARAM wParam, LPARAM lParam,
                                                UINT_PTR id, DWORD_PTR data);
    void Layout(HWND window);
    void CopyAll();
    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND text_{};
    AppWindowStyle style_;
    std::wstring resultText_;
    std::function<void()> closed_;
};

}
