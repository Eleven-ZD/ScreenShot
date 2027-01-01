#pragma once

#include "ui/CaptureUiLayout.h"
#include "editor/AnnotationDocument.h"
#include <windows.h>
#include <commctrl.h>

#include <functional>
#include <memory>
#include <string>

namespace screenshot {

enum class EditorAction {
    Select, Rectangle, Ellipse, Arrow, Pen, Highlighter, Text, Number, Mosaic,
    Undo, Redo, Copy, Save, QuickSave, Pin, Recognize, ScanCode, Scroll, Record, Close, DeleteAnnotation, NewPin, CancelRecognition,
    DuplicateAnnotation, EditAnnotationText, RecordWithAudio, RecognizeCopy, Reselect,
    CopyRecognizedText, SelectRecognizedText, ViewRecognizedText, ExitRecognition
};

enum class CaptureOption { Radius, Aspect, Shadow, Border, BorderWidth, Remember };

class AnnotationToolbar {
public:
    using ParameterChanged = std::function<void(EditorAction, AnnotationParameters, bool preview)>;
    using MenuOwner = std::function<HWND()>;
    using OptionChanged = std::function<void(CaptureOption, unsigned, bool preview)>;
    AnnotationToolbar(HINSTANCE instance, HWND owner, std::function<void(EditorAction)> action,
                      ParameterChanged parameterChanged, MenuOwner menuOwner, std::function<void()> moved,
                      OptionChanged optionChanged);
    ~AnnotationToolbar();

    /// Place the toolbar in the selection's monitor work area.
    void Show(RectPx selection, bool editingPin, bool keepEditing, bool readingText);
    /// Move the existing toolbar with the selection as its bounds change.
    void FollowSelection(RectPx selection);
    void SetRecognitionPending(bool pending) noexcept { recognitionPending_ = pending; }
    /// Update the active tool on the toolbar and in its menu.
    void SetActive(EditorAction action);
    /// Set the parameter target independently of the selected drawing tool.
    void SetParameters(EditorAction tool, AnnotationParameters parameters = {});
    std::optional<AnnotationParameters> SizeAfterSteps(int steps) const;
    std::wstring SizeLabel(AnnotationParameters parameters) const;
    /// Keep direct buttons and overflow commands in sync with the document history.
    void SetHistoryAvailability(bool undo, bool redo);
    std::optional<RectPx> ScreenBounds() const noexcept;
    std::optional<RectPx> CaptureOptionsBounds() const noexcept;
    void ShowCaptureOptions(RectPx selection, PointPx size = {}, CaptureAppearance appearance = {}, unsigned aspect = 0,
                            bool rememberAppearance = false);
    std::optional<RectPx> AdjustmentBounds() const noexcept;
    bool AdjustmentKey(UINT key);
    void CloseAdjustment();
    /// Keep the toolbar above the editor overlays without taking keyboard focus.
    void KeepAbove(std::span<const HWND> overlays) const;
    /// Collect text with a native input control and return it after the editor closes.
    void ShowText(PointPx anchor, std::function<void(std::wstring)> submit, std::wstring initial = {});
    void Close() noexcept;
    bool TextOpen() const noexcept { return textWindow_ != nullptr; }
    bool MenuOpen() const noexcept { return *menuOpen_; }

private:
    struct PaintState;
    struct AdjustmentRange;
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TextProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ButtonProc(HWND button, UINT message, WPARAM wParam, LPARAM lParam,
                                       UINT_PTR id, DWORD_PTR data);

    HWND PlaceButton(HWND parent, UINT id, const wchar_t* title, const wchar_t* hint, RectPx rect);
    void DrawButton(const DRAWITEMSTRUCT& item);
    void LayoutParameters(RectPx band);
    void DrawParameter(const DRAWITEMSTRUCT& item);
    void OpenParameterMenu(UINT control);
    void OpenParameterDropdown(UINT control);
    void DrawParameterChoice(const DRAWITEMSTRUCT& item);
    void OpenCaptureOption(UINT control);
    void DrawCaptureOption(const DRAWITEMSTRUCT& item);
    void OpenAdjustment(UINT control, RectPx panel, RectPx anchor, bool above);
    void SetAdjustment(UINT control);
    void AdjustmentCommand(UINT command);
    void DrawAdjustmentButton(const DRAWITEMSTRUCT& item);
    void DrawAdjustmentLabels(HDC dc, RECT rect);
    LRESULT DrawAdjustmentSlider(const NMCUSTOMDRAW& draw);
    AdjustmentRange AdjustmentValues() const;
    void ApplyAdjustment(bool preview);
    void UpdateMosaic(PointPx point, bool preview);
    void MoveToolbar(RectPx target, bool notify = true);
    RectPx ApplyToolbarOffset(RectPx automatic, RectPx work) const noexcept;
    void OpenMenu(std::optional<PointPx> anchor = std::nullopt);
    bool ActionEnabled(EditorAction action) const noexcept;
    void DrawBackground(HWND window);
    void LayoutTextControls(HWND window);

    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND optionsWindow_{};
    HWND adjustmentWindow_{};
    HWND tooltip_{};
    HWND hovered_{};
    HWND textWindow_{};
    HWND edit_{};
    std::function<void(EditorAction)> action_;
    ParameterChanged parameterChanged_;
    MenuOwner menuOwner_;
    std::function<void()> moved_;
    OptionChanged optionChanged_;
    std::shared_ptr<bool> menuOpen_{std::make_shared<bool>(false)};
    std::optional<PointPx> menuAnchor_;
    AnnotationParameters parameters_;
    std::function<void(std::wstring)> submit_;
    std::unique_ptr<PaintState> paint_;
    ToolbarLayout layout_;
    HMONITOR monitor_{};
    RectPx workArea_;
    RectPx selectionScreen_;
    RectPx dragStartWindow_;
    PointPx dragStartPointer_;
    PointPx toolbarOffset_;
    RectPx mosaicSlider_;
    RectPx optionsBounds_;
    RectPx toolbarBeforeDropdown_;
    std::wstring optionsLabel_;
    CaptureAppearance appearance_;
    unsigned aspect_{};
    UINT adjustment_{};
    UINT dropdownChoice_{};
    bool adjustmentPreview_{};
    bool rememberAppearance_{};
    unsigned mosaicStart_{};
    bool draggingToolbar_{};
    bool draggingMosaic_{};
    EditorAction active_{EditorAction::Select};
    EditorAction shape_{EditorAction::Rectangle};
    EditorAction parameterTool_{EditorAction::Select};
    int parameterWidthDip_{};
    bool parametersDirty_{};
    unsigned dpi_{96};
    unsigned textDpi_{96};
    bool editingPin_{};
    bool keepEditing_{};
    bool readingText_{};
    bool recognitionPending_{};
    bool canUndo_{};
    bool canRedo_{};
};

}
