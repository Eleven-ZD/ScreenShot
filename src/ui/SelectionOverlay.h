#pragma once

#include "graphics/ImageRenderer.h"
#include "editor/SelectionInteraction.h"
#include "recognition/RecognitionService.h"
#include "ui/CaptureUiStyle.h"

namespace screenshot {

enum class OverlayEventKind { Move, Press, DoubleClick, Release, Wheel, Key, KeyUp, ContextMenu, LostCapture, LostFocus, Activated };

struct OverlayEvent {
    OverlayEventKind kind;
    PointPx position;
    UINT key{};
    HWND window{};
    bool keyboard{};
    bool control{};
    bool shift{};
    bool alt{};
    bool space{};
    int wheelDelta{};
};

enum class ColorValueFormat { Hex, Rgb };

/// Format the sampled color identically for display and clipboard output.
void FormatColorValue(wchar_t (&buffer)[32], Bgra8 color, ColorValueFormat format) noexcept;

/// Immutable input snapshot for presenting all monitor overlays.
struct OverlayViewState {
    ImageSource source;
    PointPx screenOrigin;
    float viewScale{1};
    RectPx selection;
    PointPx cursor;
    std::optional<DocumentView> document;
    std::optional<RectPx> selectedAnnotation;
    std::shared_ptr<const std::vector<RecognizedWord>> recognizedWords;
    std::optional<std::pair<size_t, size_t>> textSelection;
    std::optional<size_t> hoveredWord;
    float borderWidth{capture_ui::OutlineWidth};
    bool magnifier{};
    ColorValueFormat colorFormat{ColorValueFormat::Hex};
    SelectionMode mode{SelectionMode::Rectangle};
    std::shared_ptr<const SelectionMask> mask;
    PointPx cursorScreen;
    HMONITOR infoMonitor{};
    std::optional<RectPx> toolbarScreen;
    std::optional<RectPx> captureOptionsScreen;
    std::optional<RectPx> adjustmentScreen;
    bool showHandles{};
    bool dimOutsideSelection{};
    unsigned hotEdges{};
    bool showHints{};
    bool statusHighlighted{};
    std::wstring status;
};

class SelectionOverlay {
public:
    using Input = std::function<void(const OverlayEvent&)>;
    using Presented = std::function<void(HRESULT)>;

    SelectionOverlay(HINSTANCE instance, GraphicsWorker& graphics, Input input, Presented presented);
    ~SelectionOverlay();

    HRESULT Show(const DesktopTopology& topology);
    /// Coalesce mouse updates so the graphics queue retains only the latest view.
    void Present(OverlayViewState state);
    /// Restore keyboard input to the editor overlay.
    void Focus() const;
    HWND MenuOwner() const noexcept { return focus_; }
    /// Update the cursor only when the pointer or capture belongs to the overlay.
    void SetPointer(LPCWSTR cursor);
    std::span<const HWND> Windows() const noexcept { return windows_; }
    /// Enable interaction after the initial presentation completes.
    void EnableInput();
    void Close() noexcept;

private:
    struct GraphState;
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);

    HINSTANCE instance_;
    GraphicsWorker& graphics_;
    Input input_;
    Presented presented_;
    std::shared_ptr<GraphState> state_;
    std::vector<HWND> windows_;
    HWND focus_{};
    LPCWSTR pointerResource_{};
    bool inputEnabled_{};
};

}
