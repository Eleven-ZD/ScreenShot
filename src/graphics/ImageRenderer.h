#pragma once

#include "editor/AnnotationDocument.h"

#include <array>

namespace screenshot {

/// Convert an sRGB brush to the HDR preview's linear working space when needed.
D2D1_COLOR_F PreviewColor(D2D1_COLOR_F color, float hdrWhiteNits) noexcept;

float CaptureCornerRadius(D2D1_RECT_F box, float radius) noexcept;
void DrawCaptureEffects(ID2D1DeviceContext& drawing, D2D1_RECT_F box, float radius,
                        CaptureAppearance appearance, float hdrWhiteNits, float scale = 1.f);
void DrawCaptureBorder(ID2D1DeviceContext& drawing, D2D1_RECT_F box, float radius,
                       ImageBorder border, float hdrWhiteNits, float width);

/// Manage a DirectComposition presentation surface on the graphics thread.
class CompositionSurface {
public:
    bool Matches(const GraphicsDevice& graphics, UINT width, UINT height, DXGI_FORMAT format) const noexcept;
    void Resize(GraphicsDevice& graphics, HWND window, UINT width, UINT height,
                DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM);
    void Begin(GraphicsDevice& graphics);
    void Present(GraphicsDevice& graphics);

private:
    winrt::com_ptr<IDXGISwapChain1> swapChain_;
    winrt::com_ptr<IDCompositionTarget> target_;
    winrt::com_ptr<IDCompositionVisual> visual_;
    winrt::com_ptr<ID2D1Bitmap1> bitmap_;
    uint64_t generation_{};
    UINT width_{};
    UINT height_{};
    DXGI_FORMAT format_{DXGI_FORMAT_UNKNOWN};
};

enum class RenderContent { OriginalOnly, Composited };

class ImageRenderer {
public:
    explicit ImageRenderer(GraphicsDevice& graphics, float hdrWhiteNits = 0)
        : graphics_(graphics), context_(graphics.d2d.get()), hdrWhiteNits_(hdrWhiteNits) {}

    /// Draw an image-local crop at the origin of the active drawing target.
    void DrawBase(const ImageSource& source, RectPx crop);
    /// Draw the document's original-coordinate annotations relative to the view origin.
    void DrawAnnotations(const DocumentView& view, PointPx origin, bool applyMask = true);
    /// Build the same fill geometry for preview, export and pin rendering.
    winrt::com_ptr<ID2D1PathGeometry> MaskGeometry(const SelectionMask& mask);
    /// Resolve one displayed SDR pixel for the magnifier or color picker.
    Result<Bgra8> ReadPixel(const ImageSource& source, PointPx point);
    /// Read back unannotated crop pixels for a stand-alone pin.
    Result<CpuImage> DetachBase(const ImageSource& source, RectPx crop);
    /// Composite the current document to an SDR image for clipboard or file output.
    Result<CpuImage> RenderSdr(const DocumentView& view);
    void DrawDocument(const DocumentView& view, RenderContent content = RenderContent::Composited);
    Result<CpuImage> RenderDocument(const DocumentView& view, RenderContent content);

private:
    Result<CpuImage> Render(const ImageSource& source, RectPx crop, const DocumentView* document,
                            RenderContent content = RenderContent::Composited);
    void DrawAnnotation(const ImageSource& source, const Annotation& shape);
    ID2D1StrokeStyle* AnnotationStroke(StrokePattern pattern, bool rounded = false);
    void DrawMosaic(const ImageSource& source, RectPx rect, unsigned block);
    void DrawText(const std::wstring& text, RectPx box, float size, D2D1_COLOR_F color,
                  bool centered = false);

    GraphicsDevice& graphics_;
    ID2D1DeviceContext* context_;
    float hdrWhiteNits_{};
    std::array<winrt::com_ptr<ID2D1StrokeStyle>, 3> strokeStyles_;
};

}
