#pragma once

#include "ui/CaptureUiLayout.h"
#include "editor/AnnotationDocument.h"
#include <windows.h>

#include <array>
#include <functional>
#include <memory>
#include <string>

namespace screenshot {

enum class EditorAction {
    Select, Rectangle, Ellipse, Arrow, Pen, Highlighter, Text, Number, Mosaic,
    Undo, Redo, Copy, Save, QuickSave, Pin, Recognize, ScanCode, Scroll, Record, Close, DeleteAnnotation, NewPin, CancelRecognition,
    DuplicateAnnotation, EditAnnotationText, RecordWithAudio, RecognizeCopy, Reselect
};

class AnnotationToolbar {
public:
    using ParameterChanged = std::function<void(EditorAction, AnnotationParameters, bool preview)>;
    using MenuOwner = std::function<HWND()>;
    AnnotationToolbar(HINSTANCE instance, HWND owner, std::function<void(EditorAction)> action,
                      ParameterChanged parameterChanged, MenuOwner menuOwner, std::function<void()> moved);
    ~AnnotationToolbar();

    /// Place the toolbar in the selection's monitor work area.
    void Show(RectPx selection, bool editingPin, bool keepEditing);
    /// Move the existing toolbar with the selection as its bounds change.
    void FollowSelection(RectPx selection);
    void SetRecognitionPending(bool pending) noexcept { recognitionPending_ = pending; }
    /// Update the active tool on the toolbar and in its menu.
    void SetActive(EditorAction action);
    /// Set the parameter target independently of the selected drawing tool.
    void SetParameters(EditorAction tool, AnnotationParameters parameters = {}) noexcept;
    /// Keep direct buttons and overflow commands in sync with the document history.
    void SetHistoryAvailability(bool undo, bool redo);
    std::optional<RectPx> ScreenBounds() const noexcept;
    /// Screen bounds of the quick actions and active tool settings.
    std::array<RectPx, 2> AuxiliaryBounds() const noexcept;
    /// Keep the toolbar above the editor overlays without taking keyboard focus.
    void KeepAbove(std::span<const HWND> overlays) const;
    /// Collect text with a native input control and return it after the editor closes.
    void ShowText(PointPx anchor, std::function<void(std::wstring)> submit, std::wstring initial = {});
    void Close() noexcept;
    bool TextOpen() const noexcept { return textWindow_ != nullptr; }
    bool MenuOpen() const noexcept { return *menuOpen_; }

private:
    struct PaintState;
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TextProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK ButtonProc(HWND button, UINT message, WPARAM wParam, LPARAM lParam,
                                       UINT_PTR id, DWORD_PTR data);

    HWND PlaceButton(HWND parent, UINT id, const wchar_t* title, const wchar_t* hint, RectPx rect);
    void DrawButton(const DRAWITEMSTRUCT& item);
    void LayoutParameters(RectPx band);
    void LayoutAuxiliary(RectPx selection, bool updateQuick = false);
    bool PlaceAuxiliary(HWND& panel, const wchar_t* title, RectPx bounds);
    void DrawParameter(const DRAWITEMSTRUCT& item);
    void OpenParameterMenu(UINT control);
    void UpdateMosaic(PointPx point, bool preview);
    void MoveToolbar(RectPx target);
    RectPx ApplyToolbarOffset(RectPx automatic, RectPx work) const noexcept;
    void OpenMenu(std::optional<PointPx> anchor = std::nullopt);
    bool ActionEnabled(EditorAction action) const noexcept;
    void DrawBackground(HWND window);
    void LayoutTextControls(HWND window);

    HINSTANCE instance_;
    HWND owner_;
    HWND window_{};
    HWND quickWindow_{};
    HWND optionsWindow_{};
    HWND tooltip_{};
    HWND hovered_{};
    HWND textWindow_{};
    HWND edit_{};
    std::function<void(EditorAction)> action_;
    ParameterChanged parameterChanged_;
    MenuOwner menuOwner_;
    std::function<void()> moved_;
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
    unsigned mosaicStart_{};
    bool draggingToolbar_{};
    bool draggingMosaic_{};
    EditorAction active_{EditorAction::Select};
    EditorAction parameterTool_{EditorAction::Select};
    bool parametersDirty_{};
    unsigned dpi_{96};
    unsigned textDpi_{96};
    bool editingPin_{};
    bool keepEditing_{};
    bool recognitionPending_{};
    bool canUndo_{};
    bool canRedo_{};
};

}
