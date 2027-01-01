#include "ui/PinWindow.h"
#include "ui/PinContent.h"
#include "ui/ContextMenu.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace screenshot {
namespace {

constexpr wchar_t PinClass[] = L"ScreenshotTool.Pin";
constexpr UINT EditCommand = 101;
constexpr UINT CopyCommand = 102;
constexpr UINT CloseCommand = 103;
constexpr UINT RotateLeftCommand = 104;
constexpr UINT RotateRightCommand = 105;
constexpr UINT PassthroughCommand = 106;
constexpr UINT RecognizeCommand = 107;
constexpr UINT ScanCommand = 108;
constexpr UINT ResetZoomCommand = 109;
constexpr UINT UndoApplyCommand = 110;
constexpr UINT SaveCommand = 111;
constexpr UINT OpacityCommand = 200;

}

DocumentView PinAsset::View() const {
    return {base, ImageBounds(base), annotations, mask, appearance};
}

PinAsset RebasePinAsset(std::shared_ptr<const CpuImage> base, const DocumentView& view) {
    PinAsset asset{std::move(base), {}, {}, view.appearance};
    if (view.mask) asset.mask = std::make_shared<const SelectionMask>(view.mask->Rebase({view.crop.left, view.crop.top}));
    asset.annotations.reserve(view.annotations.size());
    for (const auto& annotation : view.annotations) {
        auto local = *annotation;
        MoveAnnotation(local, {-view.crop.left, -view.crop.top});
        asset.annotations.push_back(std::make_shared<const Annotation>(std::move(local)));
    }
    return asset;
}

Result<PinAsset> MakePinAsset(ImageRenderer& renderer, const DocumentView& view) {
    if (const auto* source = std::get_if<std::shared_ptr<const CpuImage>>(&view.source);
        source && ImageBounds(view.source) == view.crop) {
        return RebasePinAsset(*source, view);
    }
    auto image = renderer.DetachBase(view.source, view.crop);
    if (const auto* error = std::get_if<Failure>(&image)) {
        return *error;
    }
    return RebasePinAsset(std::make_shared<const CpuImage>(std::get<CpuImage>(std::move(image))), view);
}

struct PinWindow::RenderState {
    CompositionSurface surface;
    std::atomic_bool closed{};
    struct Request {
        DocumentView view;
        HWND window;
        UINT width;
        UINT height;
        float opacity;
        int rotation;
    };
    std::mutex mutex;
    std::optional<Request> latest;
    bool queued{};
};

PinWindow::PinWindow(HINSTANCE instance, GraphicsWorker& graphics, Action action, Notice notice, UiPost post)
    : instance_(instance), graphics_(graphics), action_(std::move(action)), notice_(std::move(notice)), post_(std::move(post)) {}

PinWindow::~PinWindow() { Close(); }

HRESULT PinWindow::Show(PinAsset asset, PointPx anchor) {
    if (!asset.base || !asset.base->Valid()) {
        return E_INVALIDARG;
    }
    asset_ = std::move(asset);
    const POINT position{anchor.x, anchor.y};
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(position, MONITOR_DEFAULTTONEAREST), &monitor);
    const RectPx work{monitor.rcWork.left, monitor.rcWork.top, monitor.rcWork.right, monitor.rcWork.bottom};
    const auto view = DisplayView();
    const auto area = view.mask ? view.crop : DecoratedBounds(view.crop, view.appearance);
    zoom_ = std::clamp(std::min((work.Width() * 0.9f) / area.Width(),
                               (work.Height() * 0.9f) / area.Height()), 0.10f, 1.0f);
    const int width = std::max(1, static_cast<int>(std::lround(area.Width() * zoom_)));
    const int height = std::max(1, static_cast<int>(std::lround(area.Height() * zoom_)));
    const int x = std::clamp(anchor.x, work.left, std::max(work.left, work.right - width));
    const int y = std::clamp(anchor.y, work.top, std::max(work.top, work.bottom - height));
    WNDCLASSW windowClass{};
    windowClass.style = CS_DBLCLKS;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance_;
    windowClass.lpszClassName = PinClass;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&windowClass);
    state_ = std::make_shared<RenderState>();
    window_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP,
        PinClass, L"置顶贴图", WS_POPUP, x, y, width, height, nullptr, nullptr, instance_, this);
    if (!window_) {
        state_.reset();
        return LastErrorResult();
    }
    ShowWindow(window_, SW_SHOWNOACTIVATE);
    ScheduleDraw();
    return S_OK;
}

void PinWindow::ReplaceAsset(PinAsset asset) {
    asset_ = std::move(asset);
    SetZoom(zoom_);
}

void PinWindow::SetOpacity(float opacity) {
    opacity_ = std::clamp(opacity, 0.20f, 1.0f);
    ScheduleDraw();
}

void PinWindow::SetBorder(ImageBorder border) {
    if (border_ == border) return;
    border_ = border;
    SetZoom(zoom_);
}

void PinWindow::SetZoom(float zoom) {
    if (!window_ || !asset_.base) {
        return;
    }
    const auto view = DisplayView();
    const auto area = view.mask ? view.crop : DecoratedBounds(view.crop, view.appearance);
    const float maximum = std::min(4.0f, 16384.0f / std::max(area.Width(), area.Height()));
    zoom_ = std::clamp(zoom, 0.10f, maximum);
    const auto extent = RotatedPinExtent({area.Width(), area.Height()}, rotation_);
    const int width = std::max(1, static_cast<int>(std::lround(extent.x * zoom_)));
    const int height = std::max(1, static_cast<int>(std::lround(extent.y * zoom_)));
    SetWindowPos(window_, HWND_TOPMOST, 0, 0, width, height, SWP_NOMOVE | SWP_NOACTIVATE);
    ScheduleDraw();
    if (passthrough_) SetPassthrough(true);
}

PinViewState PinWindow::ViewState() const noexcept {
    return {Position(), zoom_, opacity_, rotation_, passthrough_ != nullptr};
}

void PinWindow::RotateBy(int quarterTurns) {
    rotation_ = (rotation_ + quarterTurns + 4) % 4;
    SetZoom(zoom_);
}

HRESULT PinWindow::SetPassthrough(bool enabled) {
    const auto revision = ++revision_;
    if (!enabled) {
        if (passthrough_) {
            DestroyWindow(std::exchange(passthrough_, nullptr));
            if (window_ && visible_) ShowWindow(window_, SW_SHOWNOACTIVATE);
        }
        return S_OK;
    }
    if (!window_) return E_HANDLE;
    RECT rect{};
    GetClientRect(window_, &rect);
    if (!FitsImageLimits({0, 0, rect.right, rect.bottom})) return E_INVALIDARG;
    if (!graphics_.Post([weak = weak_from_this(), post = post_, revision, rotation = rotation_,
                         view = DisplayView(), w = rect.right, h = rect.bottom](GraphicsDevice& graphics) {
        try {
            graphics.Ensure();
            auto image = ImageRenderer(graphics).RenderSdr(view);
            if (const auto* pixels = std::get_if<CpuImage>(&image)) {
                const auto rotated = RotatePinImage(*pixels, rotation);
                auto scaled = CpuImage::Allocate(w, h);
                if (rotated.Valid() && scaled.Valid()) {
                    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                        auto pixel = rotated.Pixel({x * rotated.width / w, y * rotated.height / h});
                        pixel.blue = static_cast<uint8_t>(pixel.blue * pixel.alpha / 255);
                        pixel.green = static_cast<uint8_t>(pixel.green * pixel.alpha / 255);
                        pixel.red = static_cast<uint8_t>(pixel.red * pixel.alpha / 255);
                        std::memcpy(scaled.bytes.data() + y * scaled.stride + x * 4, &pixel, sizeof(pixel));
                    }
                    post([weak, revision, scaled = std::move(scaled)] {
                        if (const auto pin = weak.lock(); pin && FAILED(pin->PublishPassthrough(scaled, revision))) {
                            pin->notice_(L"无法启用贴图鼠标穿透。");
                        }
                    });
                    return;
                }
            }
        } catch (...) {}
        post([weak, revision] {
            if (auto pin = weak.lock(); pin && revision == pin->revision_) pin->notice_(L"无法生成穿透贴图。");
        });
    })) return E_ABORT;
    return S_OK;
}

HRESULT PinWindow::PublishPassthrough(const CpuImage& image, uint64_t revision) {
    if (revision != revision_ || !window_) return S_FALSE;
    const auto position = Position();
    const HWND target = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
        WS_EX_LAYERED | WS_EX_TRANSPARENT, L"STATIC", L"", WS_POPUP, position.x, position.y,
        image.width, image.height, nullptr, nullptr, instance_, nullptr);
    if (!target) return LastErrorResult();
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = image.width;
    info.bmiHeader.biHeight = -image.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* output{};
    HDC memory = CreateCompatibleDC(nullptr);
    const HBITMAP bitmap = memory ? CreateDIBSection(memory, &info, DIB_RGB_COLORS, &output, nullptr, 0) : nullptr;
    BOOL shown{};
    if (bitmap) {
        std::memcpy(output, image.bytes.data(), image.bytes.size());
        const auto original = SelectObject(memory, bitmap);
        SIZE size{image.width, image.height};
        POINT from{};
        POINT to{position.x, position.y};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, static_cast<BYTE>(opacity_ * 255), AC_SRC_ALPHA};
        shown = UpdateLayeredWindow(target, nullptr, &to, &size, memory, &from, 0, &blend, ULW_ALPHA);
        SelectObject(memory, original);
        DeleteObject(bitmap);
    }
    if (memory) DeleteDC(memory);
    if (!shown) {
        DestroyWindow(target);
        return E_FAIL;
    }
    const bool first = !passthrough_;
    if (passthrough_) DestroyWindow(passthrough_);
    passthrough_ = target;
    if (visible_) ShowWindow(target, SW_SHOWNOACTIVATE);
    ShowWindow(window_, SW_HIDE);
    if (first) notice_(L"贴图已启用鼠标穿透。可从托盘退出穿透。");
    return S_OK;
}

void PinWindow::SetVisible(bool visible) {
    if (!window_ || visible_ == visible) return;
    visible_ = visible;
    ShowWindow(passthrough_ ? passthrough_ : window_, visible ? SW_SHOWNOACTIVATE : SW_HIDE);
    if (visible && !passthrough_) ScheduleDraw();
}

void PinWindow::Reveal() {
    if (!window_) return;
    SetVisible(true);
    SetWindowPos(passthrough_ ? passthrough_ : window_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void PinWindow::Close() noexcept {
    SetPassthrough(false);
    if (state_) {
        state_->closed.store(true);
        graphics_.Post([state = std::move(state_)](GraphicsDevice&) {});
    }
    if (window_) {
        const HWND window = window_;
        DestroyWindow(window);
        window_ = nullptr;
    }
}

void PinWindow::Refresh() { ScheduleDraw(); }

DocumentView PinWindow::View() const { return asset_.View(); }

DocumentView PinWindow::DisplayView() const {
    auto view = View();
    if (view.appearance.border == ImageBorder::None) view.appearance.border = border_;
    return view;
}

PointPx PinWindow::Position() const noexcept {
    RECT window{};
    GetWindowRect(window_, &window);
    return {window.left, window.top};
}

void PinWindow::ScheduleDraw() {
    if (!window_ || !state_) {
        return;
    }
    RECT bounds{};
    GetClientRect(window_, &bounds);
    if (bounds.right <= 0 || bounds.bottom <= 0) {
        return;
    }
    const auto state = state_;
    {
        const std::scoped_lock lock(state->mutex);
        state->latest = RenderState::Request{DisplayView(), window_, static_cast<UINT>(bounds.right),
                                             static_cast<UINT>(bounds.bottom), opacity_, rotation_};
        if (state->queued) {
            return;
        }
        state->queued = true;
    }
    graphics_.Post([state, notice = notice_](GraphicsDevice& graphics) {
        std::optional<RenderState::Request> request;
        {
            const std::scoped_lock lock(state->mutex);
            request.swap(state->latest);
            state->queued = false;
        }
        if (!request || state->closed.load()) {
            return;
        }
        try {
            graphics.Ensure();
            ImageRenderer renderer(graphics);
            state->surface.Resize(graphics, request->window, request->width, request->height);
            state->surface.Begin(graphics);
            auto drawing = graphics.d2d.get();
            if (request->opacity < 1.0f) {
                drawing->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr,
                    D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), request->opacity), nullptr);
            }
            const auto area = request->view.mask ? request->view.crop : DecoratedBounds(request->view.crop, request->view.appearance);
            const auto extent = RotatedPinExtent({area.Width(), area.Height()}, request->rotation);
            drawing->SetTransform(PinRotation(area, request->rotation) * D2D1::Matrix3x2F::Scale(
                static_cast<float>(request->width) / extent.x, static_cast<float>(request->height) / extent.y));
            try {
                renderer.DrawDocument(request->view);
            } catch (...) {
                if (request->opacity < 1.0f) drawing->PopLayer();
                drawing->EndDraw();
                drawing->SetTarget(nullptr);
                throw;
            }
            if (request->opacity < 1.0f) drawing->PopLayer();
            state->surface.Present(graphics);
        } catch (const winrt::hresult_error&) {
            if (!state->closed.load()) {
                notice(L"贴图暂时无法显示。调整窗口大小可重试。");
            }
        }
    });
}

void PinWindow::Menu(PointPx anchor) {
    const HWND owner = window_;
    ContextMenuItem opacity{0, L"不透明度", L"Ctrl+滚轮"};
    const auto current = static_cast<UINT>(std::lround(opacity_ * 100));
    for (UINT percent : {100, 80, 60, 40, 20}) {
        opacity.children.emplace_back(OpacityCommand + percent, std::to_wstring(percent) + L"%", L"", true,
                                      percent == current);
    }
    const ContextMenuItem items[]{
        {EditCommand, L"继续编辑", L"F2"},
        {UndoApplyCommand, L"撤销上次应用", {}, undoApplyAvailable_},
        {CopyCommand, L"复制贴图", L"Ctrl+C"},
        {SaveCommand, L"保存贴图…", L"Ctrl+S"},
        {RecognizeCommand, L"文字识别"},
        {ScanCommand, L"二维码识别"},
        {},
        {RotateLeftCommand, L"向左旋转 90°"},
        {RotateRightCommand, L"向右旋转 90°"},
        {ResetZoomCommand, L"原始大小"},
        std::move(opacity),
        {PassthroughCommand, L"启用鼠标穿透（可从托盘恢复）"},
        {},
        {CloseCommand, L"关闭贴图", L"左键双击"}
    };
    SetForegroundWindow(owner);
    const auto command = ShowContextMenu(owner, anchor, items);
    if (window_ != owner || !IsWindow(owner) || passthrough_) return;
    switch (command) {
    case EditCommand: action_(*this, PinAction::Edit); break;
    case UndoApplyCommand: action_(*this, PinAction::UndoApply); break;
    case CopyCommand: action_(*this, PinAction::Copy); break;
    case SaveCommand: action_(*this, PinAction::Save); break;
    case RotateLeftCommand: RotateBy(-1); break;
    case RotateRightCommand: RotateBy(1); break;
    case ResetZoomCommand: SetZoom(1.f); break;
    case PassthroughCommand:
        if (MessageBoxW(owner, L"穿透后鼠标会直接点到贴图后方。可在托盘选择“退出贴图穿透”恢复。",
                        L"启用鼠标穿透", MB_OKCANCEL | MB_DEFBUTTON2) == IDOK && window_ == owner) {
            if (FAILED(SetPassthrough(true))) notice_(L"无法启用贴图鼠标穿透。");
        }
        break;
    case RecognizeCommand: action_(*this, PinAction::Recognize); break;
    case ScanCommand: action_(*this, PinAction::ScanCode); break;
    case CloseCommand: action_(*this, PinAction::Close); break;
    default:
        if (command >= OpacityCommand + 20 && command <= OpacityCommand + 100) {
            SetOpacity(static_cast<float>(command - OpacityCommand) / 100);
        }
        break;
    }
}

LRESULT CALLBACK PinWindow::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        auto* pin = static_cast<PinWindow*>(create->lpCreateParams);
        pin->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pin));
    }
    auto* pin = reinterpret_cast<PinWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!pin) {
        return DefWindowProcW(window, message, wParam, lParam);
    }
    if (const auto keep = pin->weak_from_this().lock()) {
        return keep->HandleMessage(message, wParam, lParam);
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT PinWindow::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_LBUTTONDOWN:
        dragStart_ = PointPx{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        SetCapture(window_);
        return 0;
    case WM_MOUSEMOVE:
        if (dragStart_ && GetCapture() == window_ && (wParam & MK_LBUTTON)) {
            POINT cursor{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const auto dpi = GetDpiForWindow(window_);
            if (std::abs(cursor.x - dragStart_->x) >= GetSystemMetricsForDpi(SM_CXDRAG, dpi) ||
                std::abs(cursor.y - dragStart_->y) >= GetSystemMetricsForDpi(SM_CYDRAG, dpi)) {
                ClientToScreen(window_, &cursor);
                ReleaseCapture();
                SendMessageW(window_, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(cursor.x, cursor.y));
            }
            return 0;
        }
        break;
    case WM_LBUTTONUP:
    case WM_CANCELMODE:
        if (GetCapture() == window_) ReleaseCapture();
        dragStart_.reset();
        if (message == WM_LBUTTONUP) return 0;
        break;
    case WM_CAPTURECHANGED:
        dragStart_.reset();
        break;
    case WM_LBUTTONDBLCLK:
        action_(*this, PinAction::Close);
        return 0;
    case WM_MOUSEWHEEL: {
        const auto turns = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
        if (GET_KEYSTATE_WPARAM(wParam) & MK_CONTROL) SetOpacity(opacity_ + 0.05f * turns);
        else SetZoom(zoom_ * std::pow(1.12f, turns));
        return 0;
    }
    case WM_KEYDOWN:
        if (wParam == VK_F2) {
            action_(*this, PinAction::Edit);
            return 0;
        }
        if ((GetKeyState(VK_CONTROL) & 0x8000) && (wParam == 'C' || wParam == 'S')) {
            action_(*this, wParam == 'C' ? PinAction::Copy : PinAction::Save);
            return 0;
        }
        break;
    case WM_CONTEXTMENU:
        Menu(ContextMenuPoint(window_, lParam));
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        BeginPaint(window_, &paint);
        EndPaint(window_, &paint);
        return 0;
    }
    case WM_DPICHANGED: {
        const auto suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window_, HWND_TOPMOST, suggested->left, suggested->top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE:
        action_(*this, PinAction::Close);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window_, message, wParam, lParam);
}

}
