#pragma once

#include "recognition/RecognitionService.h"

namespace screenshot {

/// Shows selectable local results. QR payloads are displayed as text.
class RecognitionWindow {
public:
    RecognitionWindow(HINSTANCE instance, HWND owner) : instance_(instance), owner_(owner) {}
    ~RecognitionWindow();
    void Show(const RecognitionResult& result);

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND text_{};
};

}
