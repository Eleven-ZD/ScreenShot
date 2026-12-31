#include "graphics/ImageRenderer.h"

#include <d2d1_3helper.h>
#include <d2d1effects_2.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace screenshot {
namespace {

D2D1_RECT_F RectF(RectPx rect) noexcept {
    return D2D1::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top),
                       static_cast<float>(rect.right), static_cast<float>(rect.bottom));
}

D2D1_POINT_2F PointF(PointPx point) noexcept {
    return D2D1::Point2F(static_cast<float>(point.x), static_cast<float>(point.y));
}

D2D1_COLOR_F Color(Bgra8 color) noexcept {
    constexpr float scale = 1.0f / 255.0f;
    return D2D1::ColorF(color.red * scale, color.green * scale, color.blue * scale, color.alpha * scale);
}

winrt::com_ptr<ID2D1Bitmap1> WrapSurface(ID2D1DeviceContext* context, IDXGISurface* surface,
                                       D2D1_BITMAP_OPTIONS options, DXGI_FORMAT format, D2D1_ALPHA_MODE alpha) {
    winrt::com_ptr<ID2D1Bitmap1> bitmap;
    const auto properties = D2D1::BitmapProperties1(options, D2D1::PixelFormat(format, alpha), 96, 96);
    winrt::check_hresult(context->CreateBitmapFromDxgiSurface(surface, &properties, bitmap.put()));
    return bitmap;
}

std::vector<std::byte> Premultiply(const CpuImage& image) {
    auto result = image.bytes;
    for (int y = 0; y < image.height; ++y) {
        auto* row = reinterpret_cast<uint8_t*>(result.data() + y * image.stride);
        for (int x = 0; x < image.width; ++x, row += 4) {
            for (int channel = 0; channel < 3; ++channel) {
                row[channel] = static_cast<uint8_t>((row[channel] * row[3] + 127) / 255);
            }
        }
    }
    return result;
}

winrt::com_ptr<ID2D1Effect> ColorConversion(ID2D1DeviceContext* context, D2D1_COLOR_SPACE from, D2D1_COLOR_SPACE to) {
    winrt::com_ptr<ID2D1ColorContext> source;
    winrt::com_ptr<ID2D1ColorContext> destination;
    winrt::check_hresult(context->CreateColorContext(from, nullptr, 0, source.put()));
    winrt::check_hresult(context->CreateColorContext(to, nullptr, 0, destination.put()));
    winrt::com_ptr<ID2D1Effect> color;
    winrt::check_hresult(context->CreateEffect(CLSID_D2D1ColorManagement, color.put()));
    winrt::check_hresult(color->SetValue(D2D1_COLORMANAGEMENT_PROP_SOURCE_COLOR_CONTEXT, source.get()));
    winrt::check_hresult(color->SetValue(D2D1_COLORMANAGEMENT_PROP_DESTINATION_COLOR_CONTEXT, destination.get()));
    return color;
}

// HDR desktop captures already include the monitor's SDR white boost in scRGB.
void DrawConverted(ID2D1DeviceContext* context, ID2D1Bitmap1* bitmap, float inputWhite, float outputWhite,
                   bool toHdr, PointPx destination, RectPx region) {
    winrt::com_ptr<ID2D1Effect> white;
    const float gain = outputWhite / inputWhite;
    const auto matrix = D2D1::Matrix5x4F(
        gain, 0, 0, 0,
        0, gain, 0, 0,
        0, 0, gain, 0,
        0, 0, 0, 1,
        0, 0, 0, 0);
    winrt::check_hresult(context->CreateEffect(CLSID_D2D1ColorMatrix, white.put()));
    winrt::check_hresult(white->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, matrix));
    auto color = toHdr ? ColorConversion(context, D2D1_COLOR_SPACE_SRGB, D2D1_COLOR_SPACE_SCRGB)
                       : ColorConversion(context, D2D1_COLOR_SPACE_SCRGB, D2D1_COLOR_SPACE_SRGB);
    constexpr auto precision = D2D1_BUFFER_PRECISION_16BPC_FLOAT;
    if (context->IsBufferPrecisionSupported(precision)) {
        winrt::check_hresult(white->SetValue(D2D1_PROPERTY_PRECISION, precision));
        if (toHdr) winrt::check_hresult(color->SetValue(D2D1_PROPERTY_PRECISION, precision));
    }
    if (toHdr) {
        color->SetInput(0, bitmap);
        white->SetInputEffect(0, color.get());
    } else {
        white->SetInput(0, bitmap);
        color->SetInputEffect(0, white.get());
    }
    const auto target = PointF(destination);
    const auto source = RectF(region);
    context->DrawImage(toHdr ? white.get() : color.get(), &target, &source, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
}

}

D2D1_COLOR_F PreviewColor(D2D1_COLOR_F color, float hdrWhiteNits) noexcept {
    if (hdrWhiteNits <= 0.0f) return color;
    const auto linear = [scale = hdrWhiteNits / 80.0f](float channel) {
        return scale * (channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f));
    };
    return D2D1::ColorF(linear(color.r), linear(color.g), linear(color.b), color.a);
}

CpuImage CpuImage::Allocate(int width, int height) {
    if (!FitsImageLimits({0, 0, width, height})) {
        return {};
    }
    const size_t stride = static_cast<size_t>(width) * 4;
    return {width, height, stride, std::vector<std::byte>(stride * height)};
}

bool CpuImage::Valid() const noexcept {
    return FitsImageLimits({0, 0, width, height}) && stride >= static_cast<size_t>(width) * 4 &&
           stride <= (bytes.size() / static_cast<size_t>(height));
}

Bgra8 CpuImage::Pixel(PointPx point) const noexcept {
    Bgra8 color;
    if (Valid() && RectPx{0, 0, width, height}.Contains(point)) {
        std::memcpy(&color, bytes.data() + point.y * stride + point.x * 4, sizeof(color));
    }
    return color;
}

RectPx ImageBounds(const ImageSource& source) noexcept {
    if (const auto* snapshot = std::get_if<std::shared_ptr<const CaptureSnapshot>>(&source)) {
        return *snapshot ? RectPx{0, 0, (*snapshot)->bounds.Width(), (*snapshot)->bounds.Height()} : RectPx{};
    }
    const auto& image = std::get<std::shared_ptr<const CpuImage>>(source);
    return image ? RectPx{0, 0, image->width, image->height} : RectPx{};
}

bool CompositionSurface::Matches(const GraphicsDevice& graphics, UINT width, UINT height, DXGI_FORMAT format) const noexcept {
    return generation_ == graphics.generation && width_ == width && height_ == height && format_ == format && bitmap_;
}

void CompositionSurface::Resize(GraphicsDevice& graphics, HWND window, UINT width, UINT height, DXGI_FORMAT format) {
    if (Matches(graphics, width, height, format)) {
        return;
    }
    if (!width || !height || !IsWindow(window)) {
        winrt::throw_hresult(E_INVALIDARG);
    }

    if (target_ && generation_ == graphics.generation) {
        graphics.d2d->SetTarget(nullptr);
        bitmap_ = nullptr;
        winrt::check_hresult(swapChain_->ResizeBuffers(0, width, height, format, 0));
    } else {
        bitmap_ = nullptr;
        visual_ = nullptr;
        target_ = nullptr;
        swapChain_ = nullptr;
        DXGI_SWAP_CHAIN_DESC1 description{};
        description.Width = width;
        description.Height = height;
        description.Format = format;
        description.SampleDesc.Count = 1;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount = 2;
        description.Scaling = DXGI_SCALING_STRETCH;
        description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        winrt::check_hresult(graphics.dxgi->CreateSwapChainForComposition(graphics.d3d.get(), &description,
                                                                        nullptr, swapChain_.put()));
        winrt::check_hresult(graphics.composition->CreateTargetForHwnd(window, TRUE, target_.put()));
        winrt::check_hresult(graphics.composition->CreateVisual(visual_.put()));
        winrt::check_hresult(visual_->SetContent(swapChain_.get()));
        winrt::check_hresult(target_->SetRoot(visual_.get()));
        winrt::check_hresult(graphics.composition->Commit());
    }

    if (const auto chain = swapChain_.try_as<IDXGISwapChain3>()) {
        const auto color = format == DXGI_FORMAT_R16G16B16A16_FLOAT
            ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
        UINT support{};
        if (SUCCEEDED(chain->CheckColorSpaceSupport(color, &support)) &&
            (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT)) {
            winrt::check_hresult(chain->SetColorSpace1(color));
        }
    }
    winrt::com_ptr<IDXGISurface> surface;
    winrt::check_hresult(swapChain_->GetBuffer(0, IID_PPV_ARGS(surface.put())));
    bitmap_ = WrapSurface(graphics.d2d.get(), surface.get(),
                          D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                          format, D2D1_ALPHA_MODE_PREMULTIPLIED);
    generation_ = graphics.generation;
    width_ = width;
    height_ = height;
    format_ = format;
}

void CompositionSurface::Begin(GraphicsDevice& graphics) {
    graphics.d2d->SetTarget(bitmap_.get());
    graphics.d2d->SetTransform(D2D1::Matrix3x2F::Identity());
    graphics.d2d->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    graphics.d2d->BeginDraw();
    graphics.d2d->Clear(D2D1::ColorF(0, 0.0f));
}

void CompositionSurface::Present(GraphicsDevice& graphics) {
    const auto status = graphics.d2d->EndDraw();
    graphics.d2d->SetTarget(nullptr);
    winrt::check_hresult(status);
    winrt::check_hresult(swapChain_->Present(0, 0));
}

void ImageRenderer::DrawBase(const ImageSource& source, RectPx crop) {
    if (const auto* pointer = std::get_if<std::shared_ptr<const CaptureSnapshot>>(&source)) {
        const auto& snapshot = **pointer;
        if (snapshot.deviceGeneration != graphics_.generation) {
            winrt::throw_hresult(DXGI_ERROR_DEVICE_REMOVED);
        }
        // The snapshot stores desktop coordinates; the document starts at (0, 0).
        std::vector<RectPx> bounds;
        for (const auto& tile : snapshot.tiles) {
            bounds.push_back(Offset(tile.bounds, -snapshot.bounds.left, -snapshot.bounds.top));
        }
        for (const auto& placement : PlanTiles(crop, bounds)) {
            const auto& tile = snapshot.tiles[placement.sourceIndex];
            const auto surface = tile.texture.as<IDXGISurface>();
            const auto bitmap = WrapSurface(context_, surface.get(), D2D1_BITMAP_OPTIONS_NONE,
                                            tile.format, D2D1_ALPHA_MODE_IGNORE);
            const bool hdrTile = tile.format == DXGI_FORMAT_R16G16B16A16_FLOAT;
            const bool hdrPreview = hdrWhiteNits_ > 0.0f;
            if (hdrTile != hdrPreview) {
                DrawConverted(context_, bitmap.get(), hdrTile ? tile.sdrWhiteNits : 80.0f,
                    hdrPreview ? hdrWhiteNits_ : 80.0f, hdrPreview,
                    {placement.destination.left, placement.destination.top}, placement.source);
            } else {
                const auto destination = RectF(placement.destination);
                const auto rectangle = RectF(placement.source);
                context_->DrawBitmap(bitmap.get(), &destination, 1.0f,
                                     D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &rectangle);
            }
        }
        return;
    }

    const auto& image = *std::get<std::shared_ptr<const CpuImage>>(source);
    if (!image.Valid()) {
        return;
    }
    const auto region = Intersect(crop, {0, 0, image.width, image.height});
    if (region.Empty()) {
        return;
    }
    const auto premultiplied = Premultiply(image);
    winrt::com_ptr<ID2D1Bitmap1> bitmap;
    const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    winrt::check_hresult(context_->CreateBitmap(D2D1::SizeU(image.width, image.height), premultiplied.data(),
                                               static_cast<UINT32>(image.stride), &properties, bitmap.put()));
    if (hdrWhiteNits_ > 0.0f) {
        DrawConverted(context_, bitmap.get(), 80.0f, hdrWhiteNits_, true,
                      {region.left - crop.left, region.top - crop.top}, region);
        return;
    }
    const auto destination = RectF(Offset(region, -crop.left, -crop.top));
    const auto rectangle = RectF(region);
    context_->DrawBitmap(bitmap.get(), &destination, 1, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &rectangle);
}

winrt::com_ptr<ID2D1PathGeometry> ImageRenderer::MaskGeometry(const SelectionMask& mask) {
    winrt::com_ptr<ID2D1Factory> factory;
    context_->GetFactory(factory.put());
    winrt::com_ptr<ID2D1PathGeometry> path;
    winrt::check_hresult(factory->CreatePathGeometry(path.put()));
    winrt::com_ptr<ID2D1GeometrySink> sink;
    winrt::check_hresult(path->Open(sink.put()));
    sink->SetFillMode(mask.Path().empty() ? D2D1_FILL_MODE_WINDING : D2D1_FILL_MODE_ALTERNATE);
    if (!mask.Path().empty()) {
        sink->BeginFigure(PointF(mask.Path().front()), D2D1_FIGURE_BEGIN_FILLED);
        for (const auto point : mask.Path().subspan(1)) sink->AddLine(PointF(point));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    } else {
        for (const auto rect : mask.Windows()) {
            sink->BeginFigure(PointF({rect.left, rect.top}), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(PointF({rect.right, rect.top}));
            sink->AddLine(PointF({rect.right, rect.bottom}));
            sink->AddLine(PointF({rect.left, rect.bottom}));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        }
    }
    winrt::check_hresult(sink->Close());
    return path;
}

void ImageRenderer::DrawAnnotations(const DocumentView& view, PointPx origin, bool applyMask) {
    D2D1_MATRIX_3X2_F saved;
    context_->GetTransform(&saved);
    const D2D1_MATRIX_3X2_F translation = D2D1::Matrix3x2F::Translation(
        -static_cast<float>(origin.x), -static_cast<float>(origin.y));
    context_->SetTransform(translation * saved);
    const auto mask = applyMask && view.mask ? MaskGeometry(*view.mask) : nullptr;
    context_->PushAxisAlignedClip(RectF(view.crop), D2D1_ANTIALIAS_MODE_ALIASED);
    if (mask) context_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), mask.get()), nullptr);
    try {
        for (const auto& annotation : view.annotations) {
            DrawAnnotation(view.source, *annotation);
        }
    } catch (...) {
        if (mask) context_->PopLayer();
        context_->PopAxisAlignedClip();
        context_->SetTransform(saved);
        throw;
    }
    if (mask) context_->PopLayer();
    context_->PopAxisAlignedClip();
    context_->SetTransform(saved);
}

/// Reuse stroke resources while drawing the annotations in a frame.
ID2D1StrokeStyle* ImageRenderer::AnnotationStroke(StrokePattern pattern, bool rounded) {
    if (pattern == StrokePattern::Solid && !rounded) return nullptr;
    auto& style = strokeStyles_[static_cast<size_t>(pattern)];
    if (!style) {
        const auto dash = pattern == StrokePattern::Dash ? D2D1_DASH_STYLE_DASH
                        : pattern == StrokePattern::Dot ? D2D1_DASH_STYLE_DOT : D2D1_DASH_STYLE_SOLID;
        const auto properties = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 10.f, dash);
        winrt::com_ptr<ID2D1Factory> factory;
        context_->GetFactory(factory.put());
        winrt::check_hresult(factory->CreateStrokeStyle(properties, nullptr, 0, style.put()));
    }
    return style.get();
}

void ImageRenderer::DrawAnnotation(const ImageSource& source, const Annotation& shape) {
    if (shape.points.empty()) {
        return;
    }
    if (shape.tool == AnnotationTool::Text) {
        DrawText(shape.text, AnnotationBounds(shape), std::max(14.0f, shape.width * 6),
                 PreviewColor(Color(shape.color), hdrWhiteNits_));
        return;
    }
    const auto first = PointF(shape.points.front());
    const auto last = PointF(shape.points.back());
    const auto rect = MakeSelection(shape.points.front(), shape.points.back());
    const auto drawRect = RectF(rect);
    if (shape.tool == AnnotationTool::Mosaic) {
        DrawMosaic(source, rect, shape.mosaicBlock);
        return;
    }

    auto color = PreviewColor(Color(shape.color), hdrWhiteNits_);
    if (shape.tool == AnnotationTool::Highlighter) {
        color.a = 0.36f;
    }
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::check_hresult(context_->CreateSolidColorBrush(color, brush.put()));
    switch (shape.tool) {
    case AnnotationTool::Rectangle:
        context_->DrawRectangle(drawRect, brush.get(), shape.width, AnnotationStroke(shape.stroke));
        break;
    case AnnotationTool::Ellipse:
        context_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F((drawRect.left + drawRect.right) / 2,
            (drawRect.top + drawRect.bottom) / 2), rect.Width() / 2.0f, rect.Height() / 2.0f), brush.get(), shape.width, AnnotationStroke(shape.stroke));
        break;
    case AnnotationTool::Arrow: {
        context_->DrawLine(first, last, brush.get(), shape.width, AnnotationStroke(shape.stroke));
        const auto angle = std::atan2(last.y - first.y, last.x - first.x);
        const auto length = std::min(std::hypot(last.x - first.x, last.y - first.y), 5.0f * shape.width);
        const auto head = [&](D2D1_POINT_2F at, float direction) {
            for (const float offset : {-0.55f, 0.55f}) {
                const auto wing = D2D1::Point2F(at.x - length * std::cos(direction + offset),
                                               at.y - length * std::sin(direction + offset));
                context_->DrawLine(at, wing, brush.get(), shape.width);
            }
        };
        if (shape.arrowEnds != ArrowEnds::Start) head(last, angle);
        if (shape.arrowEnds != ArrowEnds::End) head(first, angle + 3.14159265f);
        break;
    }
    case AnnotationTool::Pen:
    case AnnotationTool::Highlighter: {
        const float width = shape.tool == AnnotationTool::Highlighter ? shape.width * 4 : shape.width;
        if (shape.points.size() == 1) {
            context_->FillEllipse(D2D1::Ellipse(first, width / 2, width / 2), brush.get());
            break;
        }
        winrt::com_ptr<ID2D1Factory> factory;
        context_->GetFactory(factory.put());
        winrt::com_ptr<ID2D1PathGeometry> path;
        winrt::check_hresult(factory->CreatePathGeometry(path.put()));
        winrt::com_ptr<ID2D1GeometrySink> sink;
        winrt::check_hresult(path->Open(sink.put()));
        sink->BeginFigure(first, D2D1_FIGURE_BEGIN_HOLLOW);
        for (size_t index = 1; index < shape.points.size(); ++index) {
            sink->AddLine(PointF(shape.points[index]));
        }
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        winrt::check_hresult(sink->Close());
        context_->DrawGeometry(path.get(), brush.get(), width, AnnotationStroke(shape.stroke, true));
        break;
    }
    case AnnotationTool::Number: {
        const auto radius = std::max(10.0f, shape.width * 4);
        context_->FillEllipse(D2D1::Ellipse(first, radius, radius), brush.get());
        const auto brightness = 213u * shape.color.red + 715u * shape.color.green + 72u * shape.color.blue;
        const auto ink = brightness >= 178000u ? D2D1::ColorF::Black : D2D1::ColorF::White;
        DrawText(shape.text, AnnotationBounds(shape), radius * 1.2f, PreviewColor(D2D1::ColorF(ink), hdrWhiteNits_), true);
        break;
    }
    default:
        break;
    }
}

void ImageRenderer::DrawMosaic(const ImageSource& source, RectPx rect, unsigned block) {
    rect = Intersect(rect, ImageBounds(source));
    if (rect.Empty()) {
        return;
    }
    block = std::clamp(block, 4u, 64u);
    const UINT width = (static_cast<UINT>(rect.Width()) + block - 1) / block;
    const UINT height = (static_cast<UINT>(rect.Height()) + block - 1) / block;
    winrt::com_ptr<ID2D1Device> device;
    context_->GetDevice(device.put());
    winrt::com_ptr<ID2D1DeviceContext> mosaic;
    winrt::check_hresult(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, mosaic.put()));
    const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(hdrWhiteNits_ > 0.0f ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM,
                         D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    winrt::com_ptr<ID2D1Bitmap1> bitmap;
    winrt::check_hresult(mosaic->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0, &properties, bitmap.put()));
    mosaic->SetTarget(bitmap.get());
    mosaic->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    mosaic->SetTransform(D2D1::Matrix3x2F::Scale(static_cast<float>(width) / rect.Width(),
                                                 static_cast<float>(height) / rect.Height()));
    mosaic->BeginDraw();
    mosaic->Clear(D2D1::ColorF(0, 0.0f));
    ImageRenderer renderer(graphics_, hdrWhiteNits_);
    renderer.context_ = mosaic.get();
    try {
        renderer.DrawBase(source, rect);
    } catch (...) {
        mosaic->EndDraw();
        throw;
    }
    winrt::check_hresult(mosaic->EndDraw());
    mosaic->SetTarget(nullptr);
    const auto destination = RectF(rect);
    context_->DrawBitmap(bitmap.get(), &destination, 1, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
}

void ImageRenderer::DrawText(const std::wstring& text, RectPx box, float size,
                             D2D1_COLOR_F color, bool centered) {
    winrt::com_ptr<IDWriteTextFormat> format;
    winrt::check_hresult(graphics_.text->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", format.put()));
    if (centered) {
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::check_hresult(context_->CreateSolidColorBrush(color, brush.put()));
    context_->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), format.get(), RectF(box), brush.get());
}

float CaptureCornerRadius(D2D1_RECT_F box, float radius) noexcept {
    return std::min(radius, std::min(box.right - box.left, box.bottom - box.top) / 2.f);
}

void DrawCaptureEffects(ID2D1DeviceContext& drawing, D2D1_RECT_F box, float radius,
                        CaptureAppearance appearance, float hdrWhiteNits, float scale) {
    if (!AppearancePadding(appearance)) return;
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::check_hresult(drawing.CreateSolidColorBrush(D2D1::ColorF(0), brush.put()));
    const auto fade = [&](int padding, float peak) {
        // Paint only the band outside the crop so the original edge colors stay intact.
        drawing.SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
        for (int ring = 0; ring < padding; ++ring) {
            const float spread = (ring + 0.5f) * scale;
            const float falloff = 1.f - (ring + 0.5f) / padding;
            brush->SetOpacity(falloff * falloff * peak);
            const auto outside = D2D1::RectF(box.left - spread, box.top - spread, box.right + spread, box.bottom + spread);
            drawing.DrawRoundedRectangle(D2D1::RoundedRect(outside, radius + spread, radius + spread), brush.get(), scale);
        }
    };
    const auto antialias = drawing.GetAntialiasMode();
    fade(static_cast<int>(appearance.shadow), 0.56f);
    if (appearance.border != ImageBorder::None) {
        brush->SetColor(PreviewColor(D2D1::ColorF(ImageBorderColors[static_cast<size_t>(appearance.border)]), hdrWhiteNits));
        fade(BorderGlowPadding(appearance), 0.82f);
    }
    drawing.SetAntialiasMode(antialias);
}

void DrawCaptureBorder(ID2D1DeviceContext& drawing, D2D1_RECT_F box, float radius,
                       ImageBorder border, float hdrWhiteNits, float width) {
    if (border == ImageBorder::None) return;
    width = std::min(width, 2.f * CaptureCornerRadius(box, width));
    const float inset = width / 2.f;
    box = D2D1::RectF(box.left + inset, box.top + inset, box.right - inset, box.bottom - inset);
    radius = std::max(0.f, radius - inset);
    winrt::com_ptr<ID2D1SolidColorBrush> ink;
    const auto color = D2D1::ColorF(ImageBorderColors[static_cast<size_t>(border)]);
    winrt::check_hresult(drawing.CreateSolidColorBrush(PreviewColor(color, hdrWhiteNits), ink.put()));
    drawing.DrawRoundedRectangle(D2D1::RoundedRect(box, radius, radius), ink.get(), width);
}

Result<CpuImage> ImageRenderer::Render(const ImageSource& source, RectPx crop, const DocumentView* document,
                                       RenderContent content) {
    const auto output = document && content == RenderContent::Composited && !document->mask
        ? DecoratedBounds(crop, document->appearance) : crop;
    if (!FitsImageLimits(crop) || !FitsImageLimits(output)) {
        return Failure{E_INVALIDARG, L"选区为空或过大，请调整选区。"};
    }
    try {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(output.Width());
        description.Height = static_cast<UINT>(output.Height());
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        winrt::com_ptr<ID3D11Texture2D> texture;
        winrt::check_hresult(graphics_.d3d->CreateTexture2D(&description, nullptr, texture.put()));
        const auto target = WrapSurface(context_, texture.as<IDXGISurface>().get(),
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, description.Format,
            D2D1_ALPHA_MODE_PREMULTIPLIED);
        context_->SetTarget(target.get());
        context_->SetTransform(D2D1::Matrix3x2F::Identity());
        context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        context_->BeginDraw();
        context_->Clear(D2D1::ColorF(0, 0.0f));
        try {
            if (document) DrawDocument(*document, content);
            else DrawBase(source, crop);
        } catch (...) {
            context_->EndDraw();
            context_->SetTarget(nullptr);
            throw;
        }
        const auto result = context_->EndDraw();
        context_->SetTarget(nullptr);
        winrt::check_hresult(result);

        auto image = CpuImage::Allocate(output.Width(), output.Height());
        description.Usage = D3D11_USAGE_STAGING;
        description.BindFlags = 0;
        description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        winrt::com_ptr<ID3D11Texture2D> staging;
        winrt::check_hresult(graphics_.d3d->CreateTexture2D(&description, nullptr, staging.put()));
        graphics_.immediate->CopyResource(staging.get(), texture.get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        winrt::check_hresult(graphics_.immediate->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
        for (int y = 0; y < image.height; ++y) {
            const auto* row = static_cast<const std::byte*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
            std::memcpy(image.bytes.data() + y * image.stride, row, image.stride);
        }
        graphics_.immediate->Unmap(staging.get(), 0);
        // Direct2D stores premultiplied alpha; encoders consume straight alpha.
        for (size_t offset = 0; offset < image.bytes.size(); offset += 4) {
            auto* pixel = reinterpret_cast<uint8_t*>(image.bytes.data() + offset);
            if (pixel[3] > 0 && pixel[3] < 255) {
                for (int channel = 0; channel < 3; ++channel) {
                    pixel[channel] = static_cast<uint8_t>(std::min(255, (pixel[channel] * 255 + pixel[3] / 2) / pixel[3]));
                }
            }
        }
        return image;
    } catch (const winrt::hresult_error& error) {
        return Failure{error.code(), L"图像合成失败，请重试。"};
    }
}

Result<Bgra8> ImageRenderer::ReadPixel(const ImageSource& source, PointPx point) {
    auto result = DetachBase(source, {point.x, point.y, point.x + 1, point.y + 1});
    if (auto* image = std::get_if<CpuImage>(&result)) {
        return image->Pixel({0, 0});
    }
    return std::get<Failure>(std::move(result));
}

Result<CpuImage> ImageRenderer::DetachBase(const ImageSource& source, RectPx crop) {
    return Render(source, crop, nullptr);
}

Result<CpuImage> ImageRenderer::RenderSdr(const DocumentView& view) {
    return Render(view.source, view.crop, &view, RenderContent::Composited);
}

void ImageRenderer::DrawDocument(const DocumentView& view, RenderContent content) {
    const auto appearance = content == RenderContent::Composited ? view.appearance : CaptureAppearance{};
    const auto padding = static_cast<float>(view.mask ? 0 : AppearancePadding(appearance));
    const auto box = D2D1::RectF(0, 0, static_cast<float>(view.crop.Width()), static_cast<float>(view.crop.Height()));
    const float radius = CaptureCornerRadius(box, static_cast<float>(appearance.radius));
    D2D1_MATRIX_3X2_F saved{};
    context_->GetTransform(&saved);
    const auto mask = view.mask ? MaskGeometry(*view.mask) : nullptr;
    winrt::com_ptr<ID2D1RoundedRectangleGeometry> clip;
    if (!mask && (padding || radius)) {
        winrt::com_ptr<ID2D1Factory> factory;
        context_->GetFactory(factory.put());
        winrt::check_hresult(factory->CreateRoundedRectangleGeometry(
            D2D1::RoundedRect(box, radius, radius), clip.put()));
    }
    if (padding) context_->SetTransform(D2D1::Matrix3x2F::Translation(padding, padding) * saved);
    if (mask) context_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), mask.get(),
        D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Translation(
            -static_cast<float>(view.crop.left), -static_cast<float>(view.crop.top))), nullptr);
    try {
        if (padding) DrawCaptureEffects(*context_, box, radius, appearance, hdrWhiteNits_);
        if (clip) context_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), clip.get()), nullptr);
        try {
            DrawBase(view.source, view.crop);
            if (content == RenderContent::Composited) DrawAnnotations(view, {view.crop.left, view.crop.top}, false);
        } catch (...) {
            if (clip) context_->PopLayer();
            throw;
        }
        if (clip) context_->PopLayer();
        if (mask && appearance.border != ImageBorder::None) {
            winrt::com_ptr<ID2D1SolidColorBrush> ink;
            const auto color = D2D1::ColorF(ImageBorderColors[static_cast<size_t>(appearance.border)]);
            winrt::check_hresult(context_->CreateSolidColorBrush(color, ink.put()));
            context_->SetTransform(D2D1::Matrix3x2F::Translation(
                -static_cast<float>(view.crop.left), -static_cast<float>(view.crop.top)) * saved);
            context_->DrawGeometry(mask.get(), ink.get(), appearance.borderWidth * 2.f);
        } else if (!mask) {
            DrawCaptureBorder(*context_, box, radius, appearance.border, hdrWhiteNits_, static_cast<float>(appearance.borderWidth));
        }
    } catch (...) {
        if (mask) context_->PopLayer();
        context_->SetTransform(saved);
        throw;
    }
    if (mask) context_->PopLayer();
    context_->SetTransform(saved);
}

Result<CpuImage> ImageRenderer::RenderDocument(const DocumentView& view, RenderContent content) {
    return Render(view.source, view.crop, &view, content);
}

}
