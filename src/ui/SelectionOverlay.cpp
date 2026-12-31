#include "ui/SelectionOverlay.h"

#include "ui/CaptureUiLayout.h"
#include "ui/CaptureUiStyle.h"
#include "ui/ContextMenu.h"

#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <string_view>

namespace screenshot {

void FormatColorValue(wchar_t (&buffer)[32], Bgra8 color, ColorValueFormat format) noexcept {
    const unsigned red = color.red, green = color.green, blue = color.blue;
    if (format == ColorValueFormat::Rgb) swprintf_s(buffer, L"rgb(%u, %u, %u)", red, green, blue);
    else swprintf_s(buffer, L"#%02X%02X%02X", red, green, blue);
}

namespace {

constexpr wchar_t OverlayClass[] = L"ScreenshotTool.Selection";

D2D1_RECT_F ToFloat(RectPx rect) {
    return D2D1::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top),
                       static_cast<float>(rect.right), static_cast<float>(rect.bottom));
}

using namespace capture_ui;

struct OverlayPaint {
    uint64_t generation{};
    UINT fontDpi{};
    float hdrWhiteNits{};
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::com_ptr<IDWriteTextFormat> font;
    winrt::com_ptr<IDWriteTextLayout> hintLayout;
    std::wstring hintText;
    int hintMaxWidth{};
    PointPx hintSize;

    /// Cache graphics-thread resources until the shared device is recreated.
    void Prepare(GraphicsDevice& graphics, UINT dpi) {
        if (generation == graphics.generation && fontDpi == dpi && brush && font) return;
        brush = nullptr;
        font = nullptr;
        hintLayout = nullptr;
        winrt::check_hresult(graphics.d2d->CreateSolidColorBrush(D2D1::ColorF(Text), brush.put()));
        winrt::check_hresult(graphics.text->CreateTextFormat(CaptureFont, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(ToPixels(13, dpi)),
            L"zh-CN", font.put()));
        font->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        font->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        generation = graphics.generation;
        fontDpi = dpi;
    }

    ID2D1SolidColorBrush* Ink(unsigned color, float alpha = 1) {
        brush->SetColor(PreviewColor(D2D1::ColorF(color, alpha), hdrWhiteNits));
        return brush.get();
    }

    PointPx MeasureHint(IDWriteFactory& factory, std::wstring_view label, int maxWidth) {
        if (maxWidth <= 0) return {};
        if (hintLayout && hintText == label && hintMaxWidth == maxWidth) return hintSize;
        winrt::com_ptr<IDWriteTextLayout> layout;
        if (FAILED(factory.CreateTextLayout(label.data(), static_cast<UINT32>(label.size()), font.get(),
                static_cast<float>(maxWidth), static_cast<float>(ToPixels(512, fontDpi)), layout.put()))) return {};
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        DWRITE_TEXT_METRICS metrics{};
        if (FAILED(layout->GetMetrics(&metrics))) return {};
        hintSize = {std::min(maxWidth, static_cast<int>(std::ceil(metrics.width))),
                    static_cast<int>(std::ceil(metrics.height))};
        hintText = label;
        hintMaxWidth = maxWidth;
        hintLayout = std::move(layout);
        return hintSize;
    }
};

constexpr float SelectionShadeOpacity = 0.46f;

float PreviewWhite(const ImageSource& source, HMONITOR monitor) {
    const auto* snapshot = std::get_if<std::shared_ptr<const CaptureSnapshot>>(&source);
    if (!snapshot || !*snapshot) return 0.0f;
    const auto& tiles = (*snapshot)->tiles;
    const auto tile = std::ranges::find_if(tiles, [monitor](const CapturedTile& entry) {
        return entry.monitor == monitor && entry.format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    });
    return tile != tiles.end() ? tile->sdrWhiteNits : 0.0f;
}

/// Paint the shade outside the bounding rectangle in monitor-local coordinates.
void ShadeOutside(ID2D1DeviceContext& drawing, OverlayPaint& paint, RectPx screen, RectPx selected) {
    const auto visible = Intersect(screen, selected);
    auto brush = paint.Ink(0, SelectionShadeOpacity);
    if (visible.Empty()) {
        drawing.FillRectangle(ToFloat({0, 0, screen.Width(), screen.Height()}), brush);
        return;
    }
    const auto fill = [&](RectPx rect) {
        if (!rect.Empty()) drawing.FillRectangle(ToFloat(Offset(rect, -screen.left, -screen.top)), brush);
    };
    fill({screen.left, screen.top, screen.right, visible.top});
    fill({screen.left, visible.bottom, screen.right, screen.bottom});
    fill({screen.left, visible.top, visible.left, visible.bottom});
    fill({visible.right, visible.top, screen.right, visible.bottom});
}

/// Draw a panel with the same rounded border used by the toolbar.
void DrawPanel(ID2D1DeviceContext& drawing, OverlayPaint& paint, RectPx bounds, UINT dpi, unsigned border = Border) {
    const float radius = static_cast<float>(ToPixels(PanelRadius, dpi));
    const auto box = D2D1::RoundedRect(ToFloat(bounds), radius, radius);
    drawing.FillRoundedRectangle(box, paint.Ink(Panel, 0.98f));
    drawing.DrawRoundedRectangle(box, paint.Ink(border), 1.f);
}

/// Draw one vertically centered line of overlay text.
void DrawLabel(ID2D1DeviceContext& drawing, OverlayPaint& paint, const wchar_t* label,
               RectPx bounds, unsigned color = Text) {
    drawing.DrawText(label, static_cast<UINT32>(wcslen(label)), paint.font.get(),
                     ToFloat(bounds), paint.Ink(color), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

/// Clip an irregular mask to the current crop or construct the shade inside its bounding box.
winrt::com_ptr<ID2D1PathGeometry> CombineMask(ID2D1Factory& factory, ID2D1RectangleGeometry& box,
                                             ID2D1Geometry& mask, const D2D1_MATRIX_3X2_F& viewport,
                                             D2D1_COMBINE_MODE mode) {
    winrt::com_ptr<ID2D1PathGeometry> result;
    winrt::check_hresult(factory.CreatePathGeometry(result.put()));
    winrt::com_ptr<ID2D1GeometrySink> sink;
    winrt::check_hresult(result->Open(sink.put()));
    winrt::check_hresult(box.CombineWithGeometry(&mask, mode, &viewport, sink.get()));
    winrt::check_hresult(sink->Close());
    return result;
}

/// Draw one handle per visible corner, merging corners that visually overlap.
void DrawHandles(ID2D1DeviceContext& drawing, OverlayPaint& paint, RectPx box, RectPx monitor,
                 UINT anchorDpi, unsigned hotEdges) {
    const int diameter = ToPixels(HandleDiameter, anchorDpi);
    const float radius = diameter / 2.f;
    const int right = std::max(box.left, box.right - 1);
    const int bottom = std::max(box.top, box.bottom - 1);
    const bool mergeX = right - box.left < diameter;
    const bool mergeY = bottom - box.top < diameter;
    const int x = mergeX ? box.left + (right - box.left) / 2 : box.left;
    const int y = mergeY ? box.top + (bottom - box.top) / 2 : box.top;
    const int columns = mergeX ? 1 : 2;
    const int rows = mergeY ? 1 : 2;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const PointPx center{column ? right : x, row ? bottom : y};
            const int extent = (diameter + 1) / 2 + 1;
            if (Intersect(monitor, {center.x - extent, center.y - extent,
                                    center.x + extent, center.y + extent}).Empty()) continue;
            const unsigned horizontal = mergeX ? ResizeLeft | ResizeRight : column ? ResizeRight : ResizeLeft;
            const unsigned vertical = mergeY ? ResizeTop | ResizeBottom : row ? ResizeBottom : ResizeTop;
            const bool active = (hotEdges & horizontal) && (hotEdges & vertical);
            const auto dot = D2D1::Ellipse(D2D1::Point2F(static_cast<float>(center.x - monitor.left),
                                                       static_cast<float>(center.y - monitor.top)), radius, radius);
            drawing.DrawEllipse(dot, paint.Ink(Shade), 3.f * anchorDpi / 96.f);
            drawing.FillEllipse(dot, paint.Ink(Accent, active ? 1.f : 0.85f));
            drawing.DrawEllipse(dot, paint.Ink(Text), 1.f * anchorDpi / 96.f);
        }
    }
}

/// Fit an integer pixel scale while leaving space for the color readout.
constexpr int MagnifierPadding = 3;
constexpr int MagnifierLine = 17;

/// Compute the display and sampling dimensions from the same metadata allowance.
int MagnifierHeight(int zoom, UINT dpi, bool hints) noexcept {
    return zoom * SampleSide + ToPixels(MagnifierPadding + 6 + MagnifierLine * (hints ? 4 : 2), dpi);
}

int MagnifierZoom(RectPx work, UINT dpi, bool hints) noexcept {
    return std::min({ToPixels(13, dpi), (work.Width() - 2 * ToPixels(MagnifierPadding, dpi)) / SampleSide,
                    (work.Height() - MagnifierHeight(0, dpi, hints)) / SampleSide});
}

/// Upload only the magnified patch for a CPU-backed image.
void DrawCpuSample(ID2D1DeviceContext& drawing, const CpuImage& image, RectPx crop) {
    std::array<Bgra8, SampleSide * SampleSide> pixels{};
    for (int y = 0; y < SampleSide; ++y) {
        for (int x = 0; x < SampleSide; ++x) {
            auto color = image.Pixel({crop.left + x, crop.top + y});
            const auto premultiply = [alpha = color.alpha](uint8_t channel) {
                return static_cast<uint8_t>((channel * alpha + 127) / 255);
            };
            pixels[y * SampleSide + x] = {premultiply(color.blue), premultiply(color.green),
                                          premultiply(color.red), color.alpha};
        }
    }
    winrt::com_ptr<ID2D1Bitmap1> bitmap;
    const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    winrt::check_hresult(drawing.CreateBitmap(D2D1::SizeU(SampleSide, SampleSide), pixels.data(),
                                              SampleSide * sizeof(Bgra8), properties, bitmap.put()));
    const auto bounds = D2D1::RectF(0, 0, SampleSide, SampleSide);
    drawing.DrawBitmap(bitmap.get(), &bounds, 1.f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &bounds);
}

/// Render the snapshot samples and color readout in monitor-local coordinates.
void DrawMagnifier(ID2D1DeviceContext& drawing, OverlayPaint& paint, ImageRenderer& renderer,
                   const OverlayViewState& view, RectPx panel, Bgra8 color, int zoom, UINT dpi) {
    DrawPanel(drawing, paint, panel, dpi);
    const int extent = SampleSide * zoom;
    const int x = panel.left + (panel.Width() - extent) / 2;
    const int y = panel.top + ToPixels(MagnifierPadding, dpi);
    const RectPx crop{view.cursor.x - SampleSide / 2, view.cursor.y - SampleSide / 2,
                      view.cursor.x + SampleSide / 2 + 1, view.cursor.y + SampleSide / 2 + 1};
    drawing.SetTransform(D2D1::Matrix3x2F::Scale(static_cast<float>(zoom), static_cast<float>(zoom)) *
                         D2D1::Matrix3x2F::Translation(static_cast<float>(x), static_cast<float>(y)));
    if (const auto* image = std::get_if<std::shared_ptr<const CpuImage>>(&view.source)) {
        DrawCpuSample(drawing, **image, crop);
    } else {
        renderer.DrawBase(view.source, crop);
    }
    drawing.SetTransform(D2D1::Matrix3x2F::Identity());
    const auto point = [](int x, int y) { return D2D1::Point2F(static_cast<float>(x), static_cast<float>(y)); };
    const int cx = x + SampleSide / 2 * zoom;
    const int cy = y + SampleSide / 2 * zoom;
    auto band = paint.Ink(Accent, 0.28f);
    drawing.FillRectangle(ToFloat({x, cy, cx, cy + zoom}), band);
    drawing.FillRectangle(ToFloat({cx + zoom, cy, x + extent, cy + zoom}), band);
    drawing.FillRectangle(ToFloat({cx, y, cx + zoom, cy}), band);
    drawing.FillRectangle(ToFloat({cx, cy + zoom, cx + zoom, y + extent}), band);
    auto grid = paint.Ink(Text, 0.23f);
    for (int i = 1; i < SampleSide; ++i) {
        drawing.DrawLine(point(x + i * zoom, y), point(x + i * zoom, y + extent), grid);
        drawing.DrawLine(point(x, y + i * zoom), point(x + extent, y + i * zoom), grid);
    }
    drawing.DrawRectangle(ToFloat({x, y, x + extent, y + extent}), paint.Ink(Muted, 0.70f));
    const auto center = ToFloat({cx, cy, cx + zoom, cy + zoom});
    drawing.DrawRectangle(center, paint.Ink(Shade), 3.f);
    drawing.DrawRectangle(center, paint.Ink(Text), 1.f);

    const int line = ToPixels(MagnifierLine, dpi);
    const int top = y + extent + ToPixels(4, dpi);
    const auto centered = [&](const wchar_t* label, int y, unsigned color) {
        paint.font->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        DrawLabel(drawing, paint, label, {panel.left, y, panel.right, y + line}, color);
        paint.font->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    };
    wchar_t label[64]{};
    swprintf_s(label, L"(%d, %d)", view.cursorScreen.x, view.cursorScreen.y);
    centered(label, top, Muted);
    wchar_t value[32]{};
    FormatColorValue(value, color, view.colorFormat);
    const int swatch = ToPixels(11, dpi);
    const int valueWidth = ToPixels(7 * static_cast<int>(wcslen(value)) + 19, dpi);
    const int left = panel.left + std::max(ToPixels(7, dpi), (panel.Width() - valueWidth) / 2);
    const int swatchTop = top + line + (line - swatch) / 2;
    const auto swatchRect = ToFloat({left, swatchTop, left + swatch, swatchTop + swatch});
    const auto rgb = (static_cast<unsigned>(color.red) << 16) |
                     (static_cast<unsigned>(color.green) << 8) | color.blue;
    drawing.FillRectangle(swatchRect, paint.Ink(rgb));
    drawing.DrawRectangle(swatchRect, paint.Ink(Muted));
    DrawLabel(drawing, paint, value, {left + swatch + ToPixels(6, dpi), top + line, panel.right, top + 2 * line});
    if (!view.document && view.showHints) {
        centered(L"Shift  切换格式", top + 2 * line, Muted);
        centered(L"C  复制色值", top + 3 * line, Muted);
    }
}

}

struct SelectionOverlay::GraphState {
    struct Screen {
        HWND window;
        MonitorInfo monitor;
        RectPx work;
        CompositionSurface surface;
        OverlayPaint paint;
    };
    std::vector<Screen> screens;
    std::mutex mutex;
    std::optional<OverlayViewState> latest;
    bool queued{};
    bool first{true};
    std::atomic_bool closed{};
};

SelectionOverlay::SelectionOverlay(HINSTANCE instance, GraphicsWorker& graphics, Input input, Presented presented)
    : instance_(instance), graphics_(graphics), input_(std::move(input)), presented_(std::move(presented)) {}

SelectionOverlay::~SelectionOverlay() { Close(); }

HRESULT SelectionOverlay::Show(const DesktopTopology& topology) {
    Close();
    WNDCLASSW windowClass{};
    windowClass.style = CS_DBLCLKS;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance_;
    windowClass.lpszClassName = OverlayClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    if (!RegisterClassW(&windowClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return LastErrorResult();
    }
    state_ = std::make_shared<GraphState>();
    POINT cursor{};
    GetCursorPos(&cursor);
    for (const auto& monitor : topology.monitors) {
        const RectPx area = monitor.bounds;
        HWND window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
            OverlayClass, L"截图选区", WS_POPUP, area.left, area.top, area.Width(), area.Height(),
            nullptr, nullptr, instance_, this);
        if (!window) {
            const auto result = LastErrorResult();
            Close();
            return result;
        }
        windows_.push_back(window);
        MONITORINFO info{sizeof(info)};
        const RectPx work = GetMonitorInfoW(monitor.handle, &info)
            ? RectPx{info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom} : area;
        state_->screens.push_back({window, monitor, work, {}, {}});
        if (!focus_ || area.Contains({cursor.x, cursor.y})) {
            focus_ = window;
        }
        ShowWindow(window, SW_SHOWNOACTIVATE);
    }
    return windows_.empty() ? E_FAIL : S_OK;
}

void SelectionOverlay::Present(OverlayViewState view) {
    if (!state_) {
        return;
    }
    const auto state = state_;
    {
        const std::scoped_lock lock(state->mutex);
        state->latest = std::move(view);
        if (state->queued) {
            return;
        }
        state->queued = true;
    }
    graphics_.Post([state, completion = presented_](GraphicsDevice& graphics) {
        std::optional<OverlayViewState> view;
        {
            const std::scoped_lock lock(state->mutex);
            view.swap(state->latest);
            state->queued = false;
        }
        if (!view || state->closed.load()) {
            return;
        }

        try {
            graphics.Ensure();
            // Use the same handle centers on both sides of a mixed-DPI monitor seam.
            const auto anchor = std::ranges::find_if(state->screens, [&](const GraphState::Screen& screen) {
                return screen.monitor.handle == view->infoMonitor;
            });
            const UINT handleDpi = anchor == state->screens.end() ? 96 : anchor->monitor.dpi;
            for (auto& screen : state->screens) {
                if (state->closed.load()) {
                    return;
                }
                const auto bounds = screen.monitor.bounds;
                const auto dpi = screen.monitor.dpi;
                const float hdrWhiteNits = PreviewWhite(view->source, screen.monitor.handle);
                const auto format = hdrWhiteNits > 0.0f ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
                ImageRenderer renderer(graphics, hdrWhiteNits);
                const RectPx local = Offset(bounds, -view->screenOrigin.x, -view->screenOrigin.y);
                const auto selection = ScaleBounds(view->selection, view->viewScale);
                const auto world = Offset(selection, view->screenOrigin.x, view->screenOrigin.y);
                const bool cursorHere = bounds.Contains(view->cursorScreen);
                const bool showInfo = !world.Empty() && screen.monitor.handle == view->infoMonitor &&
                    !view->captureOptionsScreen;
                const bool colorHint = !view->document && view->showHints;
                const int zoom = MagnifierZoom(screen.work, dpi, colorHint);
                const bool magnify = view->magnifier && cursorHere && zoom >= 2 &&
                                     ImageBounds(view->source).Contains(view->cursor) &&
                                     screen.work.Width() >= ToPixels(112, dpi);
                wchar_t coordinates[40]{}, dimensions[40]{};
                if (showInfo) {
                    swprintf_s(coordinates, L"%d, %d", world.left, world.top);
                    swprintf_s(dimensions, L"%d × %d px", view->selection.Width(), view->selection.Height());
                }
                const int positionWidth = ToPixels(16 + 7 * static_cast<int>(wcslen(coordinates)), dpi);
                const int sizeWidth = ToPixels(20 + 7 * static_cast<int>(wcslen(dimensions)), dpi);
                const auto auxiliary = std::array{view->captureOptionsScreen.value_or(RectPx{}),
                    view->adjustmentScreen.value_or(RectPx{})};
                const auto panels = ArrangeOverlayPanels(screen.work, showInfo ? world : RectPx{}, view->cursorScreen,
                    {positionWidth + sizeWidth, ToPixels(26, dpi)},
                    magnify ? PointPx{std::min(screen.work.Width(), std::max(ToPixels(146, dpi),
                                      zoom * SampleSide + 2 * ToPixels(MagnifierPadding, dpi))),
                                      MagnifierHeight(zoom, dpi, colorHint)} : PointPx{},
                    view->toolbarScreen, dpi, auxiliary);
                std::optional<Bgra8> color;
                if (!panels.magnifier.Empty()) {
                    if (const auto* image = std::get_if<std::shared_ptr<const CpuImage>>(&view->source)) {
                        color = (*image)->Pixel(view->cursor);
                    } else {
                        auto sample = ImageRenderer(graphics).ReadPixel(view->source, view->cursor);
                        if (const auto* pixel = std::get_if<Bgra8>(&sample)) color = *pixel;
                    }
                }
                screen.paint.hdrWhiteNits = hdrWhiteNits;
                screen.paint.Prepare(graphics, dpi);
                screen.surface.Resize(graphics, screen.window, local.Width(), local.Height(), format);
                screen.surface.Begin(graphics);
                auto drawing = graphics.d2d.get();
                try {
                    const bool scaled = view->viewScale != 1.0f;
                    const auto viewport = D2D1::Matrix3x2F::Scale(view->viewScale, view->viewScale) *
                        D2D1::Matrix3x2F::Translation(-static_cast<float>(local.left), -static_cast<float>(local.top));
                    if (scaled) {
                        drawing->SetTransform(viewport);
                        renderer.DrawBase(view->source, ImageBounds(view->source));
                        drawing->SetTransform(D2D1::Matrix3x2F::Identity());
                    } else {
                        renderer.DrawBase(view->source, local);
                    }
                    auto& paint = screen.paint;
                    if (view->dimOutsideSelection) ShadeOutside(*drawing, paint, local, selection);
                    const auto mask = view->document ? view->document->mask : view->mask;
                    const auto box = ToFloat(Offset(selection, -local.left, -local.top));
                    const auto appearance = view->document && !mask ? view->document->appearance : CaptureAppearance{};
                    const float radius = CaptureCornerRadius(box, appearance.radius * view->viewScale);
                    winrt::com_ptr<ID2D1PathGeometry> outline;
                    winrt::com_ptr<ID2D1RoundedRectangleGeometry> rounded;
                    if (mask && !Intersect(local, selection).Empty()) {
                        const auto geometry = renderer.MaskGeometry(*mask);
                        winrt::com_ptr<ID2D1Factory> factory;
                        drawing->GetFactory(factory.put());
                        winrt::com_ptr<ID2D1RectangleGeometry> rectangle;
                        winrt::check_hresult(factory->CreateRectangleGeometry(box, rectangle.put()));
                        if (view->dimOutsideSelection) {
                            const auto shade = CombineMask(*factory, *rectangle, *geometry, viewport, D2D1_COMBINE_MODE_EXCLUDE);
                            drawing->FillGeometry(shade.get(), paint.Ink(0, SelectionShadeOpacity));
                        }
                        outline = CombineMask(*factory, *rectangle, *geometry, viewport, D2D1_COMBINE_MODE_INTERSECT);
                    } else if (radius > 0 && !Intersect(local, selection).Empty()) {
                        winrt::com_ptr<ID2D1Factory> factory;
                        drawing->GetFactory(factory.put());
                        winrt::check_hresult(factory->CreateRoundedRectangleGeometry(
                            D2D1::RoundedRect(box, radius, radius), rounded.put()));
                        if (view->dimOutsideSelection) {
                            winrt::com_ptr<ID2D1RectangleGeometry> rectangle;
                            winrt::check_hresult(factory->CreateRectangleGeometry(box, rectangle.put()));
                            const auto corners = CombineMask(*factory, *rectangle, *rounded,
                                D2D1::Matrix3x2F::Identity(), D2D1_COMBINE_MODE_EXCLUDE);
                            drawing->FillGeometry(corners.get(), paint.Ink(0, SelectionShadeOpacity));
                        }
                    }
                    DrawCaptureEffects(*drawing, box, radius, appearance, hdrWhiteNits, view->viewScale);
                    if (view->document) {
                        if (rounded) drawing->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), rounded.get()), nullptr);
                        try {
                            if (scaled) {
                                drawing->SetTransform(viewport);
                                renderer.DrawAnnotations(*view->document, {});
                                drawing->SetTransform(D2D1::Matrix3x2F::Identity());
                            } else {
                                renderer.DrawAnnotations(*view->document, {local.left, local.top});
                            }
                        } catch (...) {
                            drawing->SetTransform(D2D1::Matrix3x2F::Identity());
                            if (rounded) drawing->PopLayer();
                            throw;
                        }
                        if (rounded) drawing->PopLayer();
                    }
                    if (view->recognizedWords && !selection.Empty()) {
                        const auto paintWord = [&](size_t index, bool selected, bool hovered) {
                            const auto& word = (*view->recognizedWords)[index];
                            const auto clipped = Intersect(word.bounds, view->selection);
                            if (clipped.Empty()) return;
                            const auto visibleWord = Offset(ScaleBounds(clipped, view->viewScale), -local.left, -local.top);
                            if (Intersect(visibleWord, {0, 0, local.Width(), local.Height()}).Empty()) return;
                            const auto highlight = ToFloat(visibleWord);
                            if (selected || hovered) {
                                const float radius = static_cast<float>(ToPixels(2, dpi));
                                const auto rounded = D2D1::RoundedRect(highlight, radius, radius);
                                drawing->FillRoundedRectangle(rounded, paint.Ink(Accent, selected ? 0.38f : 0.16f));
                                drawing->DrawRoundedRectangle(rounded, paint.Ink(Accent), dpi / 96.f);
                            } else {
                                drawing->DrawLine(D2D1::Point2F(highlight.left, highlight.bottom),
                                                  D2D1::Point2F(highlight.right, highlight.bottom),
                                                  paint.Ink(Accent, 0.68f), dpi / 96.f);
                            }
                        };
                        ID2D1Geometry* textClip = outline ? static_cast<ID2D1Geometry*>(outline.get()) : rounded.get();
                        if (textClip) drawing->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), textClip), nullptr);
                        for (size_t i = 0; i < view->recognizedWords->size(); ++i) {
                            const bool selected = view->textSelection && i >= view->textSelection->first &&
                                                  i <= view->textSelection->second;
                            paintWord(i, selected, view->hoveredWord == i);
                        }
                        if (textClip) drawing->PopLayer();
                    }
                    if (!selection.Empty()) {
                        const float stroke = view->borderWidth * dpi / 96.f;
                        const float outerStroke = stroke + 2.f * dpi / 96.f;
                        if (outline) {
                            drawing->DrawGeometry(outline.get(), paint.Ink(Shade, 0.86f), outerStroke);
                            drawing->DrawGeometry(outline.get(), paint.Ink(Accent), stroke);
                        } else if (!mask) {
                            if (appearance.border != ImageBorder::None) {
                                DrawCaptureBorder(*drawing, box, radius, appearance.border, hdrWhiteNits,
                                    appearance.borderWidth * view->viewScale);
                            } else {
                                const auto frame = D2D1::RoundedRect(box, radius, radius);
                                drawing->DrawRoundedRectangle(frame, paint.Ink(Shade, 0.86f), outerStroke);
                                drawing->DrawRoundedRectangle(frame, paint.Ink(Accent), stroke);
                            }
                        }
                        if (view->selectedAnnotation) {
                            drawing->DrawRectangle(ToFloat(Offset(ScaleBounds(*view->selectedAnnotation, view->viewScale),
                                                                 -local.left, -local.top)),
                                                   paint.Ink(Accent), dpi / 96.f);
                        }
                        if (view->showHandles && !mask) DrawHandles(*drawing, paint, world, bounds, handleDpi, view->hotEdges);
                    }
                    const auto client = [&](RectPx rect) { return Offset(rect, -bounds.left, -bounds.top); };
                    if (!panels.info.Empty()) {
                        auto card = client(panels.info);
                        DrawPanel(*drawing, paint, card, dpi);
                        const int padding = ToPixels(9, dpi);
                        if (card.Width() >= positionWidth + sizeWidth) {
                            const int divider = card.left + positionWidth;
                            DrawLabel(*drawing, paint, coordinates, {card.left + padding, card.top, divider, card.bottom}, Muted);
                            drawing->DrawLine(D2D1::Point2F(static_cast<float>(divider), static_cast<float>(card.top + padding)),
                                              D2D1::Point2F(static_cast<float>(divider), static_cast<float>(card.bottom - padding)),
                                              paint.Ink(Border));
                            card.left = divider;
                        }
                        card.left += padding;
                        DrawLabel(*drawing, paint, dimensions, card);
                    }
                    const auto label = !view->status.empty() ? view->status.c_str()
                        : view->document || !view->showHints ? nullptr
                        : view->mode == SelectionMode::Freeform ? L"自由选区 · Tab 切换 · Ctrl+Z 撤回 · Ctrl+C 复制 · Enter 确认"
                        : view->mode == SelectionMode::MultiWindow ? L"多窗口选区 · 再次点击可移除 · Tab 切换 · Ctrl+Z 撤回 · Ctrl+C 复制 · Enter 确认"
                        : L"矩形选区 · WASD 微移光标 · Ctrl+C 复制 · Tab 切换 · Z 放大镜 · Esc 取消";
                    if (label && cursorHere) {
                        const int gap = ToPixels(12, dpi);
                        const int paddingX = ToPixels(10, dpi);
                        const int paddingY = ToPixels(6, dpi);
                        const auto size = paint.MeasureHint(*graphics.text, label,
                            std::min(ToPixels(540, dpi), screen.work.Width() - 2 * gap - 2 * paddingX));
                        const int width = size.x + 2 * paddingX;
                        const int height = size.y + 2 * paddingY;
                        const PointPx anchors[]{
                            {screen.work.left + gap, screen.work.top + gap},
                            {screen.work.right - gap - width, screen.work.top + gap},
                            {screen.work.left + gap, screen.work.bottom - gap - height},
                            {screen.work.right - gap - width, screen.work.bottom - gap - height}
                        };
                        for (const auto position : anchors) {
                            const RectPx hint{position.x, position.y, position.x + width, position.y + height};
                            if (!size.x || !size.y || Intersect(hint, screen.work) != hint ||
                                !Intersect(hint, panels.info).Empty() || !Intersect(hint, panels.magnifier).Empty() ||
                                (view->toolbarScreen && !Intersect(hint, *view->toolbarScreen).Empty()) ||
                                (view->captureOptionsScreen && !Intersect(hint, *view->captureOptionsScreen).Empty()) ||
                                (view->adjustmentScreen && !Intersect(hint, *view->adjustmentScreen).Empty()) ||
                                hint.Contains(view->cursorScreen)) continue;
                            const auto card = client(hint);
                            DrawPanel(*drawing, paint, card, dpi, view->statusHighlighted ? Accent : Border);
                            drawing->DrawTextLayout(D2D1::Point2F(static_cast<float>(card.left + paddingX),
                                                                 static_cast<float>(card.top + paddingY)),
                                                    paint.hintLayout.get(), paint.Ink(view->statusHighlighted ? Text : Muted),
                                                    D2D1_DRAW_TEXT_OPTIONS_CLIP);
                            break;
                        }
                    }
                    if (color) DrawMagnifier(*drawing, paint, renderer, *view, client(panels.magnifier), *color, zoom, dpi);
                } catch (...) {
                    drawing->EndDraw();
                    drawing->SetTarget(nullptr);
                    throw;
                }
                screen.surface.Present(graphics);
            }
            if (std::exchange(state->first, false) && !state->closed.load()) {
                completion(S_OK);
            }
        } catch (const winrt::hresult_error& error) {
            if (!state->closed.load()) {
                completion(error.code());
            }
        } catch (...) {
            if (!state->closed.load()) {
                completion(E_FAIL);
            }
        }
    });
}

void SelectionOverlay::EnableInput() {
    inputEnabled_ = true;
    Focus();
}

void SelectionOverlay::Focus() const {
    if (!focus_) return;
    if (GetForegroundWindow() != focus_) SetForegroundWindow(focus_);
    if (GetFocus() != focus_) SetFocus(focus_);
}

void SelectionOverlay::SetPointer(LPCWSTR cursor) {
    if (pointerResource_ == cursor) return;
    pointerResource_ = cursor;
    POINT point{};
    GetCursorPos(&point);
    const auto active = GetCapture() ? GetCapture() : WindowFromPoint(point);
    if (std::ranges::find(windows_, active) != windows_.end()) SetCursor(LoadCursorW(nullptr, cursor));
}

void SelectionOverlay::Close() noexcept {
    inputEnabled_ = false;
    if (state_) {
        state_->closed.store(true);
        auto state = std::move(state_);
        graphics_.Post([state = std::move(state)](GraphicsDevice&) {});
        if (GetCapture() && std::ranges::find(windows_, GetCapture()) != windows_.end()) {
            ReleaseCapture();
        }
    }
    for (const auto window : windows_) {
        DestroyWindow(window);
    }
    windows_.clear();
    focus_ = nullptr;
}

LRESULT CALLBACK SelectionOverlay::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* overlay = reinterpret_cast<SelectionOverlay*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!overlay) {
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        return 0;
    }
    if (!overlay->inputEnabled_) {
        return DefWindowProcW(window, message, wParam, lParam);
    }

    POINT position{};
    GetCursorPos(&position);
    const PointPx point{position.x, position.y};
    switch (message) {
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, overlay->pointerResource_ ? overlay->pointerResource_ : IDC_CROSS));
        return TRUE;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        overlay->focus_ = window;
        SetCapture(window);
        const auto kind = message == WM_LBUTTONDOWN ? OverlayEventKind::Press : OverlayEventKind::DoubleClick;
        OverlayEvent press{kind, point, 0, window};
        press.space = (GetKeyState(VK_SPACE) & 0x8000) != 0;
        overlay->input_(press);
        return 0;
    }
    case WM_MOUSEMOVE:
        overlay->input_({.kind = OverlayEventKind::Move, .position = point, .window = window,
                         .shift = (wParam & MK_SHIFT) != 0});
        return 0;
    case WM_MOUSEWHEEL:
        if (const auto hovered = WindowFromPoint(position);
            std::ranges::find(overlay->windows_, hovered) != overlay->windows_.end()) {
            overlay->input_({.kind = OverlayEventKind::Wheel, .position = point, .window = window,
                             .wheelDelta = GET_WHEEL_DELTA_WPARAM(wParam)});
        }
        return 0;
    case WM_LBUTTONUP:
        overlay->input_({.kind = OverlayEventKind::Release, .position = point, .window = window,
                         .shift = (wParam & MK_SHIFT) != 0});
        if (GetCapture() == window) {
            ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        overlay->input_({OverlayEventKind::LostCapture, point, 0, window});
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wParam == VK_APPS || (wParam == VK_F10 && (GetKeyState(VK_SHIFT) & 0x8000))) {
            return DefWindowProcW(window, message, wParam, lParam);
        }
        overlay->input_({OverlayEventKind::Key, point, static_cast<UINT>(wParam), window, true,
            (GetKeyState(VK_CONTROL) & 0x8000) != 0, (GetKeyState(VK_SHIFT) & 0x8000) != 0,
            (GetKeyState(VK_MENU) & 0x8000) != 0});
        return 0;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if (wParam == VK_SHIFT || (wParam >= VK_LEFT && wParam <= VK_DOWN)) {
            overlay->input_({.kind = OverlayEventKind::KeyUp, .position = point, .key = static_cast<UINT>(wParam),
                             .window = window, .shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0});
            return 0;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE) {
            overlay->input_({OverlayEventKind::Activated, point, 0, window});
        }
        break;
    case WM_KILLFOCUS:
        overlay->input_({OverlayEventKind::LostFocus, point, 0, window});
        break;
    case WM_CONTEXTMENU: {
        const bool keyboard = GET_X_LPARAM(lParam) == -1 && GET_Y_LPARAM(lParam) == -1;
        overlay->input_({OverlayEventKind::ContextMenu, ContextMenuPoint(window, lParam), 0, window, keyboard});
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
