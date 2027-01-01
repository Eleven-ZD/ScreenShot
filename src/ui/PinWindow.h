#pragma once

#include "graphics/ImageRenderer.h"

namespace screenshot {

/// Self-contained crop and annotation data independent of the screenshot session.
struct PinAsset {
    std::shared_ptr<const CpuImage> base;
    std::vector<std::shared_ptr<const Annotation>> annotations;
    std::shared_ptr<const SelectionMask> mask;
    CaptureAppearance appearance{};

    DocumentView View() const;
};

/// Extract only the selected pixels and rebase the annotations for pinning.
Result<PinAsset> MakePinAsset(ImageRenderer& renderer, const DocumentView& view);
PinAsset RebasePinAsset(std::shared_ptr<const CpuImage> base, const DocumentView& view);

enum class PinAction { Edit, Copy, Recognize, ScanCode, Close, UndoApply, Save };

struct PinViewState {
    PointPx position;
    float zoom{1};
    float opacity{1};
    int rotation{};
    bool passthrough{};
};

class PinWindow : public std::enable_shared_from_this<PinWindow> {
public:
    using Action = std::function<void(PinWindow&, PinAction)>;
    using Notice = std::function<void(std::wstring)>;

    using UiPost = std::function<bool(std::function<void()>)>;

    PinWindow(HINSTANCE instance, GraphicsWorker& graphics, Action action, Notice notice, UiPost post);
    ~PinWindow();

    HRESULT Show(PinAsset asset, PointPx anchor);
    void ReplaceAsset(PinAsset asset);
    void SetUndoApplyAvailable(bool available) noexcept { undoApplyAvailable_ = available; }
    void SetOpacity(float opacity);
    void SetBorder(ImageBorder border);
    void SetZoom(float zoom);
    void RotateBy(int quarterTurns);
    HRESULT SetPassthrough(bool enabled);
    /// Show or hide the pin without altering its editing or pass-through state.
    void SetVisible(bool visible);
    /// Show the pin and raise it above other pins without taking focus.
    void Reveal();
    bool Visible() const noexcept { return window_ && visible_; }
    PinViewState ViewState() const noexcept;
    const PinAsset& Asset() const noexcept { return asset_; }
    void Close() noexcept;
    void Refresh();
    DocumentView View() const;
    PointPx Position() const noexcept;

private:
    struct RenderState;
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);
    void Menu(PointPx anchor);
    void ScheduleDraw();
    DocumentView DisplayView() const;
    HRESULT PublishPassthrough(const CpuImage& pixels, uint64_t revision);

    HINSTANCE instance_;
    GraphicsWorker& graphics_;
    Action action_;
    Notice notice_;
    UiPost post_;
    HWND passthrough_{};
    uint64_t revision_{};
    int rotation_{};
    HWND window_{};
    std::shared_ptr<RenderState> state_;
    PinAsset asset_;
    float opacity_{1};
    float zoom_{1};
    ImageBorder border_{ImageBorder::Blue};
    std::optional<PointPx> dragStart_;
    bool undoApplyAvailable_{};
    bool visible_{true};
};

}
