#include "ui/SelectionOverlay.h"

#include <windowsx.h>

#include <algorithm>
#include <cwchar>

namespace screenshot {
namespace {

constexpr wchar_t OverlayClass[] = L"ScreenshotTool.Selection";

D2D1_RECT_F ToFloat(RectPx rect) {
    return D2D1::RectF(static_cast<float>(rect.left), static_cast<float>(rect.top),
                       static_cast<float>(rect.right), static_cast<float>(rect.bottom));
}

void ShadeOutside(ID2D1DeviceContext* drawing, RectPx screen, RectPx selected) {
    const auto visible = Intersect(screen, selected);
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::check_hresult(drawing->CreateSolidColorBrush(D2D1::ColorF(0x141d28, 0.47f), brush.put()));
    if (visible.Empty()) {
        drawing->FillRectangle(ToFloat({0, 0, screen.Width(), screen.Height()}), brush.get());
        return;
    }
    const auto fill = [&](RectPx rect) {
        if (!rect.Empty()) {
            drawing->FillRectangle(ToFloat(Offset(rect, -screen.left, -screen.top)), brush.get());
        }
    };
    fill({screen.left, screen.top, screen.right, visible.top});
    fill({screen.left, visible.bottom, screen.right, screen.bottom});
    fill({screen.left, visible.top, visible.left, visible.bottom});
    fill({visible.right, visible.top, screen.right, visible.bottom});
}

void DrawLabel(GraphicsDevice& graphics, const wchar_t* label, RectPx bounds, float size) {
    auto drawing = graphics.d2d.get();
    winrt::com_ptr<IDWriteTextFormat> font;
    winrt::check_hresult(graphics.text->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", font.put()));
    font->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    winrt::com_ptr<ID2D1SolidColorBrush> background;
    winrt::com_ptr<ID2D1SolidColorBrush> foreground;
    winrt::check_hresult(drawing->CreateSolidColorBrush(D2D1::ColorF(0x172233, 0.97f), background.put()));
    winrt::check_hresult(drawing->CreateSolidColorBrush(D2D1::ColorF(0xffffff), foreground.put()));
    drawing->FillRectangle(ToFloat(bounds), background.get());
    bounds.left += 6;
    drawing->DrawText(label, static_cast<UINT32>(wcslen(label)), font.get(), ToFloat(bounds), foreground.get());
}

void DrawMagnifier(GraphicsDevice& graphics, ImageRenderer& renderer, const OverlayViewState& view,
                   RectPx screen, Bgra8 color, UINT dpi) {
    constexpr int sample = 11;
    const int zoom = std::max(3, MulDiv(7, dpi, 96));
    const int extent = sample * zoom;
    const int labelWidth = std::max(extent, MulDiv(180, dpi, 96));
    const int padding = MulDiv(18, dpi, 96);
    const int labelHeight = MulDiv(23, dpi, 96);
    if (screen.Width() < labelWidth || screen.Height() < extent + labelHeight) {
        return;
    }
    const int cursorX = view.cursor.x - screen.left;
    const int cursorY = view.cursor.y - screen.top;
    const int x = std::clamp(cursorX + padding + labelWidth < screen.Width()
        ? cursorX + padding : cursorX - labelWidth - padding, 0, screen.Width() - labelWidth);
    const int y = std::clamp(cursorY + padding + extent + labelHeight < screen.Height()
        ? cursorY + padding : cursorY - extent - labelHeight - padding, 0, screen.Height() - extent - labelHeight);
    const RectPx crop{view.cursor.x - sample / 2, view.cursor.y - sample / 2,
                      view.cursor.x + sample / 2 + 1, view.cursor.y + sample / 2 + 1};
    auto drawing = graphics.d2d.get();
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::check_hresult(drawing->CreateSolidColorBrush(D2D1::ColorF(0x2fb7a6), brush.put()));
    drawing->SetTransform(D2D1::Matrix3x2F::Scale(static_cast<float>(zoom), static_cast<float>(zoom)) *
                          D2D1::Matrix3x2F::Translation(static_cast<float>(x), static_cast<float>(y)));
    try {
        renderer.DrawBase(view.source, crop);
    } catch (...) {
        drawing->SetTransform(D2D1::Matrix3x2F::Identity());
        throw;
    }
    drawing->SetTransform(D2D1::Matrix3x2F::Identity());
    const int centerX = x + sample / 2 * zoom;
    const int centerY = y + sample / 2 * zoom;
    drawing->DrawRectangle(ToFloat({centerX, centerY, centerX + zoom, centerY + zoom}), brush.get());
    drawing->DrawRectangle(ToFloat({x, y, x + extent, y + extent}), brush.get());
    wchar_t label[64]{};
    swprintf_s(label, L"%d, %d   #%02X%02X%02X", view.cursor.x + view.screenOrigin.x,
               view.cursor.y + view.screenOrigin.y, color.red, color.green, color.blue);
    DrawLabel(graphics, label, {x, y + extent, x + labelWidth, y + extent + labelHeight},
              static_cast<float>(MulDiv(12, dpi, 96)));
}

}

struct SelectionOverlay::GraphState {
    struct Screen {
        HWND window;
        MonitorInfo monitor;
        CompositionSurface surface;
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
        state_->screens.push_back({window, monitor, {}});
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
            ImageRenderer renderer(graphics);
            for (auto& screen : state->screens) {
                if (state->closed.load()) {
                    return;
                }
                const RectPx local = Offset(screen.monitor.bounds, -view->screenOrigin.x, -view->screenOrigin.y);
                const bool magnify = view->magnifier && local.Contains(view->cursor) &&
                                     ImageBounds(view->source).Contains(view->cursor);
                Bgra8 color;
                if (magnify) {
                    auto sample = renderer.ReadPixel(view->source, view->cursor);
                    if (const auto* pixel = std::get_if<Bgra8>(&sample)) {
                        color = *pixel;
                    }
                }
                screen.surface.Resize(graphics, screen.window, local.Width(), local.Height());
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
                    const auto selection = ScaleBounds(view->selection, view->viewScale);
                    ShadeOutside(drawing, local, selection);
                    const auto mask = view->document ? view->document->mask : view->mask;
                    if (mask && !selection.Empty()) {
                        const auto geometry = renderer.MaskGeometry(*mask);
                        winrt::com_ptr<ID2D1Factory> factory;
                        drawing->GetFactory(factory.put());
                        winrt::com_ptr<ID2D1RectangleGeometry> box;
                        winrt::check_hresult(factory->CreateRectangleGeometry(
                            ToFloat(Offset(selection, -local.left, -local.top)), box.put()));
                        winrt::com_ptr<ID2D1PathGeometry> difference;
                        winrt::check_hresult(factory->CreatePathGeometry(difference.put()));
                        winrt::com_ptr<ID2D1GeometrySink> sink;
                        winrt::check_hresult(difference->Open(sink.put()));
                        winrt::check_hresult(box->CombineWithGeometry(geometry.get(), D2D1_COMBINE_MODE_EXCLUDE,
                            &viewport, sink.get()));
                        winrt::check_hresult(sink->Close());
                        winrt::com_ptr<ID2D1SolidColorBrush> shade;
                        winrt::check_hresult(drawing->CreateSolidColorBrush(D2D1::ColorF(0x141d28, 0.47f), shade.put()));
                        drawing->FillGeometry(difference.get(), shade.get());
                    }
                    if (view->document) {
                        if (scaled) {
                            drawing->SetTransform(viewport);
                            renderer.DrawAnnotations(*view->document, {});
                            drawing->SetTransform(D2D1::Matrix3x2F::Identity());
                        } else {
                            renderer.DrawAnnotations(*view->document, {local.left, local.top});
                        }
                    }
                    if (!selection.Empty()) {
                        winrt::com_ptr<ID2D1SolidColorBrush> outline;
                        winrt::check_hresult(drawing->CreateSolidColorBrush(D2D1::ColorF(0x2fb7a6), outline.put()));
                        const auto box = ToFloat(Offset(selection, -local.left, -local.top));
                        drawing->DrawRectangle(box, outline.get(), 1.5f);
                        if (view->selectedAnnotation) {
                            drawing->DrawRectangle(ToFloat(Offset(ScaleBounds(*view->selectedAnnotation, view->viewScale), -local.left, -local.top)),
                                                   outline.get(), 1);
                        }
                        const PointPx corner{selection.left, selection.top};
                        if (local.Contains(corner)) {
                            wchar_t dimensions[32]{};
                            swprintf_s(dimensions, L"%d × %d", view->selection.Width(), view->selection.Height());
                            const int x = std::min(selection.left - local.left, std::max(0, local.Width() - 110));
                            const int y = std::max(0, selection.top - local.top - 20);
                            DrawLabel(graphics, dimensions, {x, y, x + 110, y + 20}, 12);
                        }
                    }
                    if (!view->document && local.Contains(view->cursor)) {
                        const wchar_t* label = view->mode == SelectionMode::Freeform ? L"自由选区 · 回车确认"
                            : view->mode == SelectionMode::MultiWindow ? L"多窗口 · 回车确认"
                            : L"矩形选区 · Tab 切换模式";
                        DrawLabel(graphics, label, {12, 12, 190, 37}, 13);
                    }
                    if (magnify) {
                        DrawMagnifier(graphics, renderer, *view, local, color, screen.monitor.dpi);
                    }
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
    if (focus_) {
        SetForegroundWindow(focus_);
        SetFocus(focus_);
    }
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
    case WM_LBUTTONDOWN:
        overlay->focus_ = window;
        SetCapture(window);
        overlay->input_({OverlayEventKind::Press, point, 0, window});
        return 0;
    case WM_MOUSEMOVE:
        overlay->input_({OverlayEventKind::Move, point, 0, window});
        return 0;
    case WM_LBUTTONUP:
        overlay->input_({OverlayEventKind::Release, point, 0, window});
        if (GetCapture() == window) {
            ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        overlay->input_({OverlayEventKind::LostCapture, point, 0, window});
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        overlay->input_({OverlayEventKind::Key, point, static_cast<UINT>(wParam), window});
        return 0;
    case WM_RBUTTONUP:
        overlay->input_({OverlayEventKind::Cancel, point, 0, window});
        return 0;
    default:
        return DefWindowProcW(window, message, wParam, lParam);
    }
}

}
