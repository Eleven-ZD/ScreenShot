#pragma once

#include "app/CaptureMetrics.h"
#include "app/Settings.h"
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

#include <array>
#include <deque>

namespace screenshot {

enum class CaptureCommand { Region, ActiveWindow, AllDisplays, LastRegion, RegionCopy };

class CaptureSession {
public:
    using UiPost = std::function<bool(std::function<void()>)>;

    CaptureSession(HINSTANCE instance, HWND owner, bool measure, UiPost post,
                   std::function<void(const std::wstring&)> notice,
                   std::function<Settings()> settings, std::function<bool(bool)> setRecognitionCopy,
                   std::function<bool(std::optional<CaptureAppearance>)> saveCaptureAppearance);
    ~CaptureSession();

    /// Start a screenshot from the tray; one active session owns the capture source.
    void Start(CaptureCommand command, HWND activeWindow = nullptr);
    void Cancel() noexcept;
    void OnTopologyChanged();
    bool CanStart() const noexcept { return state_ == State::Idle && !busy_; }
    bool HasLastRegion() const noexcept { return lastRegion_.has_value(); }
    /// Reject worker results from a cancelled or replaced session.
    bool AcceptsResult(uint64_t sessionId) const noexcept;
    static bool AcceptsResult(bool active, uint64_t current, uint64_t received) noexcept {
        return active && current == received;
    }
    /// Make a pin from owned clipboard pixels without opening a screenshot session.
    void PastePin();
    void RestorePin();
    void ExitPinPassthrough();
    void TogglePinsVisible();
    bool AnyPinVisible() const noexcept;
    struct PinListing {
        std::weak_ptr<PinWindow> pin;
        PointPx size;
        bool visible{};
    };
    std::vector<PinListing> CurrentPins() const;
    void RevealPin(const std::weak_ptr<PinWindow>& pin);
    void CloseAllPins();
    void SetPinBorder(ImageBorder border);
    void FinishLive();
    bool ReadyToRecord() const noexcept;
    void CancelLive();
    bool CanControlLive() const noexcept;
    void SaveLongCapture();
    bool HasLastSavedImage() const noexcept { return !lastSavedImage_.empty(); }
    void CopyLastSavedPath();
    void OpenLastSavedFolder() const;
    bool IsStreaming() const noexcept { return live_ && live_->Active(); }
    bool HasLongCapture() const noexcept { return !longResults_.empty(); }
    bool HasRestorablePin() const noexcept { return pinHistory_.Newest() != nullptr; }
    /// Retry a busy clipboard without blocking the window message loop.
    void OnTimer(UINT_PTR timer);

private:
    class IoWorker;
    enum class State { Idle, Acquiring, Selecting, Editing, Live };
    enum class Drag { None, NewSelection, MoveCrop, ResizeCrop, Shape, MoveAnnotation, Outside };
    enum class Output { Copy, Save, QuickSave, Pin, NewPin };

    void ShowSource(ImageSource source, PointPx screenOrigin, std::optional<DocumentView> initial,
                    float viewScale = 1.0f, bool resume = false);
    void OnPresented(uint64_t sessionId, HRESULT result, int64_t timestamp);
    void Interact(const OverlayEvent& event);
    /// Open the edit menu at the pointer or the current selection.
    void ShowEditMenu(const OverlayEvent& event, PointPx imagePoint);
    /// Revert an unfinished crop or annotation drag.
    void CancelDrag();
    bool ConfirmDiscard(const wchar_t* message);
    void CloseEditor();
    void CancelRecognition();
    void Press(PointPx point, PointPx screen, bool moveSelection);
    void Move(PointPx point, bool constrainShape = false);
    void Release(PointPx point, bool constrainShape);
    void Key(UINT key, bool control = false, bool shift = false, bool alt = false);
    /// Commit one history entry for a sequence of keyboard moves.
    void CommitNudge();
    bool Nudge(UINT key, bool control, bool resize);
    void AdjustToolSize(int steps);
    void ConfirmRegion(RectPx crop, std::shared_ptr<const SelectionMask> mask = {},
                       std::optional<EditorAction> action = {});
    void RunAfterCaptureAction();
    void ShowAfterCaptureMenu();
    void Edit(EditorAction action);
    void BeginEdit(RectPx crop, std::shared_ptr<const SelectionMask> mask = {},
                   std::vector<std::shared_ptr<const Annotation>> initial = {});
    void Snap(PointPx point);
    void Reselect();
    std::optional<WindowCandidate> SelectionWindow(PointPx screen) const noexcept;
    LPCWSTR CursorShape(bool inside, unsigned edges) const noexcept;
    void StartLive(LiveMode mode, bool chooseAudio = false);
    void CompleteLive(uint64_t id, LiveOutcome outcome);
    void RestoreEditor();
    void RecognizeView(const DocumentView& view, RecognitionKind kind, uint64_t session, bool copyText = false);
    void ShowRecognitionResult(const RecognitionResult& result, uint64_t session);
    void Refresh();
    void RefreshToolbar();
    /// Restore editor input while keeping the toolbar above each monitor overlay.
    void FocusEditor();
    std::shared_ptr<const Annotation> SelectedAnnotation() const;
    void ApplyParameters(EditorAction target, AnnotationParameters parameters, bool preview = false);
    void ApplyCaptureOption(CaptureOption option, unsigned choice, bool preview);
    void ClearInlineRecognition() noexcept;
    bool InteractInlineRecognition(const OverlayEvent& event, PointPx point);
    std::optional<size_t> FindRecognizedWord(PointPx point, bool nearest) const;
    void CopyRecognizedText();
    void DuplicateAnnotation();
    void EditAnnotationText();
    bool EditTextAt(PointPx point);
    /// Hit-test the crop edges against the physical pointer position.
    unsigned HitCropEdges() const noexcept;
    void CopyColor(PointPx point);
    void Submit(Output output, DocumentView view, uint64_t sessionId, int rotation = 0);
    void BeginCopy(ClipboardPayload payload, uint64_t sessionId);
    void FinishOutput(uint64_t sessionId, std::wstring message, bool success, Output output = Output::Copy);
    bool AddPin(PinAsset asset, PointPx anchor, std::optional<PinViewState> state = {});
    void InteractPin(PinWindow& pin, PinAction action);
    bool ArchiveAndClosePin(PinWindow& pin);

    HINSTANCE instance_;
    HWND owner_;
    bool measure_;
    UiPost post_;
    std::function<void(const std::wstring&)> notice_;
    std::function<Settings()> settings_;
    std::function<bool(bool)> setRecognitionCopy_;
    std::function<bool(std::optional<CaptureAppearance>)> saveCaptureAppearance_;
    Settings preferences_;
    CaptureAppearance appearance_;
    CaptureAppearance savedAppearance_;
    unsigned aspect_{};
    GraphicsWorker graphics_;
    ScreenCapture capture_{graphics_};
    std::unique_ptr<IoWorker> io_;
    std::unique_ptr<LiveCaptureSession> live_;
    std::unique_ptr<RecordingPreview> recordingPreview_;
    std::deque<CompletedScroll> longResults_;
    std::unique_ptr<SelectionOverlay> overlay_;
    std::unique_ptr<AnnotationToolbar> toolbar_;
    std::unique_ptr<AnnotationDocument> document_;
    std::vector<std::shared_ptr<PinWindow>> pins_;
    PinHistory pinHistory_;
    std::unique_ptr<RecognitionService> recognition_;
    std::unique_ptr<RecognitionWindow> recognitionWindow_;
    uint64_t recognitionId_{};
    bool recognitionPending_{};
    std::shared_ptr<const RecognitionResult> inlineRecognition_;
    std::optional<size_t> textAnchor_;
    std::optional<size_t> textEnd_;
    std::optional<size_t> hoveredWord_;
    bool draggingText_{};
    bool selectingGesture_{};
    uint64_t savedRevision_{};
    std::wstring editorStatus_;
    std::weak_ptr<PinWindow> editingPin_;
    DesktopTopology topology_;
    ImageSource source_;
    State state_{State::Idle};
    SelectionInteraction selection_;
    ColorValueFormat colorFormat_{ColorValueFormat::Hex};
    std::unique_ptr<ElementHitTest> elementHit_;
    std::optional<ElementHitRequest> hitRequest_;
    uint64_t hitSequence_{};
    uint64_t sessionId_{};
    CaptureTiming timing_;
    CaptureMetrics metrics_;
    PointPx origin_;
    float viewScale_{1};
    PointPx cursor_;
    PointPx cursorScreen_;
    PointPx anchor_;
    RectPx crop_;
    RectPx startingCrop_;
    std::optional<RectPx> lastRegion_;
    std::filesystem::path lastSavedImage_;
    std::vector<std::pair<RectPx, UINT>> lastMonitorLayout_;
    bool rememberRegion_{};
    bool copyOnConfirm_{};
    bool confirmInitialCapture_{};
    std::optional<RectPx> nudgeStart_;
    unsigned nudgeKeys_{};
    bool nudgingAnnotation_{};
    Drag drag_{Drag::None};
    unsigned edges_{};
    std::optional<AnnotationTool> tool_;
    int toolWheelDelta_{};
    std::array<AnnotationParameters, static_cast<size_t>(AnnotationTool::Mosaic) + 1> toolParameters_;
    std::optional<Annotation> draft_;
    std::optional<Annotation> beforeDrag_;
    std::optional<Annotation> parameterPreview_;
    std::optional<AnnotationId> selected_;
    bool busy_{};
    unsigned clipboardAttempts_{};
    uint64_t clipboardSession_{};
    uint64_t clipboardIntent_{};
    std::optional<ClipboardPayload> clipboard_;
};

}
