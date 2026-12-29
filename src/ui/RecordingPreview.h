#pragma once

#include "recording/AnimationExport.h"

namespace screenshot {

/// Owns a completed video and coordinates user-triggered preview and exports.
class RecordingPreview {
public:
    RecordingPreview(HINSTANCE instance, HWND owner) : instance_(instance), owner_(owner) {}
    ~RecordingPreview();
    void Show(RecordingArtifact artifact);

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Export(unsigned mode);
    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    std::optional<RecordingArtifact> artifact_;
    std::jthread worker_;
    bool exporting_{};
};

}
