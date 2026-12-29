#pragma once

#include "capture/LiveCapture.h"
#include "graphics/ImageTypes.h"

namespace screenshot {

enum class LiveControl { Complete, Cancel, ToggleAuto };
enum class LiveMode { Scroll, Record };

/// Small control window excluded from capture where the platform supports it.
class LiveCaptureControls {
public:
    using Action = std::function<void(LiveControl, int, int)>;
    LiveCaptureControls(HINSTANCE instance, HWND owner) : instance_(instance), owner_(owner) {}
    ~LiveCaptureControls();
    HRESULT Show(LiveMode mode, const LiveCaptureRequest& request, bool autoAvailable, Action action);
    void Update(std::wstring text, std::shared_ptr<const CpuImage> preview = {});
    void Close();

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND status_{};
    Action action_;
    LiveMode mode_{};
    bool autoAvailable_{};
    std::shared_ptr<const CpuImage> preview_;
};

}
