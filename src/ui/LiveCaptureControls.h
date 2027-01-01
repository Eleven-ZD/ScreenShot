#pragma once

#include "capture/LiveCapture.h"
#include "graphics/ImageTypes.h"
#include "recording/Mp4Writer.h"
#include "scroll/ScrollStitcher.h"
#include "ui/AppWindowStyle.h"

namespace screenshot {

enum class LiveControl { Complete, Cancel, ToggleAuto, TogglePause, ToggleMute, StartRecording, SetFrameRate };
enum class LiveMode { Scroll, Record };

/// Small control window excluded from capture where the platform supports it.
class LiveCaptureControls {
public:
    using Action = std::function<void(LiveControl, int, int)>;
    using RegionChanged = std::function<bool(RectPx)>;
    LiveCaptureControls(HINSTANCE instance, HWND owner) : instance_(instance), owner_(owner) {}
    ~LiveCaptureControls();
    HRESULT Show(LiveMode mode, const LiveCaptureRequest& request, ScrollDirection direction,
                 RecordingOptions recording, Action action, RegionChanged regionChanged);
    void Update(std::wstring text);
    void UpdateScrollPreview(RectPx bounds, RectPx viewport, std::shared_ptr<const CpuImage> preview);
    void Close();
    void BeginRecording();
    void StartClock(ULONGLONG firstFrame);
    void SetEnding(const wchar_t* status) noexcept;
    void SetAutoRunning(int direction) noexcept;
    void SetPaused(bool paused);
    void SetMuted(bool muted);

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK FrameProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK PreviewProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK MoveButtonProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
                                           UINT_PTR id, DWORD_PTR data);
    void ShowCaptureFrame();
    void PositionCaptureFrame();
    void ApplyRecordingRegion(RectPx region);
    bool CanResizeRegion() const noexcept;
    void StartRegionDrag(HWND control, PointPx pointer, unsigned edges);
    void DragRecordingRegion(PointPx pointer);
    void EndRegionDrag() noexcept;
    void ChooseFrameRate();
    void CreateToolbarButtons();
    void RefreshFonts();
    void LayoutToolbar();
    void PaintToolbar();
    void DrawToolbarButton(const DRAWITEMSTRUCT& item) const;
    void SetButtonHint(UINT id, const wchar_t* label) noexcept;
    void ToggleTrim();
    void InvalidateReadout() const;
    void ShowScrollPreview(RectPx work);
    void PaintPreview();
    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND frame_{};
    HWND previewWindow_{};
    HWND tooltip_{};
    HFONT recordFont_{};
    HFONT iconFont_{};
    AppWindowStyle style_;
    RectPx captureRegion_;
    RectPx monitorBounds_;
    RectPx workArea_;
    RectPx dragRegion_;
    std::optional<PointPx> dragPointer_;
    HWND previousForeground_{};
    unsigned resizeEdges_{};
    RectPx toolbarReadout_;
    RectPx scrollBounds_;
    RectPx scrollViewport_;
    RectPx previewBounds_;
    int toolbarDivider_{};
    ULONGLONG firstFrame_{};
    ULONGLONG pausedAt_{};
    ULONGLONG pausedTime_{};
    unsigned fps_{30};
    bool excluded_{};
    bool frameExcluded_{};
    bool recording_{};
    Action action_;
    RegionChanged regionChanged_;
    LiveMode mode_{};
    ScrollDirection scrollDirection_{};
    int autoDirection_{};
    bool trimVisible_{};
    bool recordAudio_{};
    bool muted_{};
    bool ending_{};
    wchar_t endingStatus_[96]{};
    std::wstring scrollStatus_;
    std::shared_ptr<const CpuImage> preview_;
};

}
