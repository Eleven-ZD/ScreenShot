#pragma once

#include "graphics/ImageRenderer.h"
#include "editor/SelectionInteraction.h"

namespace screenshot {

enum class OverlayEventKind { Move, Press, Release, Key, Cancel, LostCapture };

struct OverlayEvent {
    OverlayEventKind kind;
    PointPx position;
    UINT key{};
    HWND window{};
};

/// Immutable input snapshot for presenting all monitor overlays.
struct OverlayViewState {
    ImageSource source;
    PointPx screenOrigin;
    float viewScale{1};
    RectPx selection;
    PointPx cursor;
    std::optional<DocumentView> document;
    std::optional<RectPx> selectedAnnotation;
    bool magnifier{};
    SelectionMode mode{SelectionMode::Rectangle};
    std::shared_ptr<const SelectionMask> mask;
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
    void Focus() const;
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
    bool inputEnabled_{};
};

}
