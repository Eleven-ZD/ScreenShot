#pragma once

#include "capture/LiveCapture.h"
#include "graphics/ImageTypes.h"
#include "recording/Mp4Writer.h"
#include "ui/AppWindowStyle.h"

namespace screenshot {

enum class LiveControl { Complete, Cancel, ToggleAuto, TogglePause, ToggleMute };
enum class LiveMode { Scroll, Record };

/// Small control window excluded from capture where the platform supports it.
class LiveCaptureControls {
public:
    using Action = std::function<void(LiveControl, int, int)>;
    LiveCaptureControls(HINSTANCE instance, HWND owner) : instance_(instance), owner_(owner) {}
    ~LiveCaptureControls();
    HRESULT Show(LiveMode mode, const LiveCaptureRequest& request, bool autoAvailable,
                 RecordingOptions recording, Action action);
    void Update(std::wstring text, std::shared_ptr<const CpuImage> preview = {});
    void Close();
    void StartClock(ULONGLONG firstFrame);
    void SetEnding(const wchar_t* status) noexcept;
    void SetAutoRunning(bool running) noexcept;
    void SetPaused(bool paused);
    void SetMuted(bool muted);

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK FrameProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK RecordButtonProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                              UINT_PTR id, DWORD_PTR data);
    LRESULT RecordMessage(UINT message, WPARAM wParam, LPARAM lParam);
    void ShowRecordingFrame(RectPx monitor);
    void CreateRecordButtons();
    void RefreshRecordFonts();
    void LayoutRecording();
    void PaintRecording();
    void DrawRecordButton(const DRAWITEMSTRUCT& item) const;
    void SetRecordHint(UINT id, const wchar_t* label);
    void Layout();
    void UpdateClock() const;
    void PaintPreview();
    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND frame_{};
    HWND tooltip_{};
    HWND hovered_{};
    HFONT recordFont_{};
    HFONT iconFont_{};
    AppWindowStyle style_;
    RectPx captureRegion_;
    RectPx workArea_;
    RectPx grip_;
    ULONGLONG firstFrame_{};
    ULONGLONG pausedAt_{};
    ULONGLONG pausedTime_{};
    unsigned recordDpi_{96};
    unsigned fps_{30};
    bool excluded_{};
    Action action_;
    LiveMode mode_{};
    bool autoAvailable_{};
    bool recordAudio_{};
    bool muted_{};
    bool ending_{};
    std::wstring recordStatus_;
    std::shared_ptr<const CpuImage> preview_;
};

}
