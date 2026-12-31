#pragma once

#include "recording/AnimationExport.h"
#include "ui/AppWindowStyle.h"

namespace screenshot {

/// Owns completed videos and the state of user-triggered playback and exports.
class RecordingPreview {
public:
    RecordingPreview(HINSTANCE instance, HWND owner) : instance_(instance), owner_(owner) {}
    ~RecordingPreview();
    void Show(RecordingArtifact artifact);

private:
    enum class ExportState { Idle, ChoosingPath, SavingVideo, ExportingAnimation, Cancelling };
    struct Item {
        RecordingArtifact artifact;
        std::filesystem::path lastExport;
        bool savedMp4{};
    };

    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    void Layout(HWND window);
    void Export(unsigned mode);
    void RequestCancel();
    void RefreshStatus();
    void FinishExport(HRESULT result);
    void NextRecording(bool keepCurrent);
    void CloseCurrent();

    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    AppWindowStyle style_;
    std::optional<Item> current_;
    std::deque<Item> pending_;
    std::jthread worker_;
    ExportState exportState_{ExportState::Idle};
    std::filesystem::path destination_;
    std::wstring feedback_;
};

}
