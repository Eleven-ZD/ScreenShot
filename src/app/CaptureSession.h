#pragma once

#include "app/CaptureMetrics.h"
#include "app/LiveCaptureSession.h"
#include "capture/ElementHitTest.h"
#include "editor/SelectionInteraction.h"
#include "io/ClipboardImage.h"
#include "ui/AnnotationToolbar.h"
#include "ui/PinWindow.h"
#include "ui/PinHistory.h"
#include "ui/SelectionOverlay.h"
#include "ui/RecognitionWindow.h"
#include "ui/RecordingPreview.h"

namespace screenshot {

enum class CaptureCommand { Region, ActiveWindow, AllDisplays };

class CaptureSession {
public:
    using UiPost = std::function<bool(std::function<void()>)>;

    CaptureSession(HINSTANCE instance, HWND owner, bool measure, UiPost post,
                   std::function<void(const std::wstring&)> notice,
                   std::function<std::filesystem::path()> saveDirectory);
    ~CaptureSession();

    /// Start a screenshot from the tray; one active session owns the capture source.
    void Start(CaptureCommand command, HWND activeWindow = nullptr);
    void Cancel() noexcept;
    void OnTopologyChanged();
    /// Reject worker results from a cancelled or replaced session.
    bool AcceptsResult(uint64_t sessionId) const noexcept;
    static bool AcceptsResult(bool active, uint64_t current, uint64_t received) noexcept {
        return active && current == received;
    }
    /// Make a pin from owned clipboard pixels without opening a screenshot session.
    void PastePin();
    void RestorePin();
    void ExitPinPassthrough();
    void FinishLive();
    void SaveLongCapture();
    bool IsStreaming() const noexcept { return live_ && live_->Active(); }
    bool HasLongCapture() const noexcept { return longResult_.has_value(); }
    /// Retry a busy clipboard without blocking the window message loop.
    void OnTimer(UINT_PTR timer);

private:
    class IoWorker;
    enum class State { Idle, Acquiring, Selecting, Editing, Live };
    enum class Drag { None, NewSelection, MoveCrop, ResizeCrop, Shape, MoveAnnotation };
    enum class Output { Copy, Save, QuickSave, Pin };

    void ShowSource(ImageSource source, PointPx screenOrigin, std::optional<DocumentView> initial,
                    float viewScale = 1.0f, bool resume = false);
    void OnPresented(uint64_t sessionId, HRESULT result, int64_t timestamp);
    void Interact(const OverlayEvent& event);
    void Press(PointPx point, PointPx screen);
    void Move(PointPx point);
    void Release(PointPx point);
    void Key(UINT key);
    void Edit(EditorAction action);
    void BeginEdit(RectPx crop, std::shared_ptr<const SelectionMask> mask = {});
    void Snap(PointPx point);
    void StartLive(LiveMode mode);
    void CompleteLive(uint64_t id, LiveOutcome outcome);
    void RestoreEditor();
    void RecognizeView(const DocumentView& view, RecognitionKind kind, uint64_t session);
    void Refresh();
    void RefreshToolbar();
    void CopyColor(PointPx point);
    void Submit(Output output, const DocumentView& view, uint64_t sessionId, int rotation = 0);
    void BeginCopy(ClipboardPayload payload, uint64_t sessionId);
    void FinishOutput(uint64_t sessionId, std::wstring message, bool success);
    bool AddPin(PinAsset asset, PointPx anchor, std::optional<PinViewState> state = {});
    void InteractPin(PinWindow& pin, PinAction action);

    HINSTANCE instance_;
    HWND owner_;
    bool measure_;
    UiPost post_;
    std::function<void(const std::wstring&)> notice_;
    std::function<std::filesystem::path()> saveDirectory_;
    GraphicsWorker graphics_;
    ScreenCapture capture_{graphics_};
    std::unique_ptr<IoWorker> io_;
    std::unique_ptr<LiveCaptureSession> live_;
    std::unique_ptr<RecordingPreview> recordingPreview_;
    std::optional<CompletedScroll> longResult_;
    std::unique_ptr<SelectionOverlay> overlay_;
    std::unique_ptr<AnnotationToolbar> toolbar_;
    std::unique_ptr<AnnotationDocument> document_;
    std::vector<std::shared_ptr<PinWindow>> pins_;
    PinHistory pinHistory_;
    std::unique_ptr<RecognitionService> recognition_;
    std::unique_ptr<RecognitionWindow> recognitionWindow_;
    uint64_t recognitionId_{};
    std::weak_ptr<PinWindow> editingPin_;
    DesktopTopology topology_;
    ImageSource source_;
    State state_{State::Idle};
    SelectionInteraction selection_;
    std::unique_ptr<ElementHitTest> elementHit_;
    std::optional<ElementHitRequest> hitRequest_;
    uint64_t hitSequence_{};
    int64_t lastHitMs_{};
    uint64_t sessionId_{};
    CaptureTiming timing_;
    CaptureMetrics metrics_;
    PointPx origin_;
    float viewScale_{1};
    PointPx cursor_;
    PointPx anchor_;
    RectPx crop_;
    RectPx startingCrop_;
    Drag drag_{Drag::None};
    unsigned edges_{};
    std::optional<AnnotationTool> tool_;
    std::optional<Annotation> draft_;
    std::optional<Annotation> beforeDrag_;
    std::optional<AnnotationId> selected_;
    bool busy_{};
    unsigned clipboardAttempts_{};
    uint64_t clipboardSession_{};
    std::optional<ClipboardPayload> clipboard_;
};

}
