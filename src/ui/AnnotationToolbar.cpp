#include "ui/AnnotationToolbar.h"
#include "ui/CaptureUiStyle.h"
#include "ui/ContextMenu.h"
#include "ui/ToolbarIcons.h"

#include <commctrl.h>
#include <dwrite.h>
#include <imm.h>
#include <shellscalingapi.h>
#include <winrt/base.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <string_view>

namespace screenshot {
namespace {
using namespace capture_ui;

constexpr wchar_t ToolbarClass[] = L"ScreenshotTool.Toolbar";
constexpr wchar_t TextClass[] = L"ScreenshotTool.TextInput";
constexpr UINT FirstButton = 200;
constexpr UINT MoreButton = 199;
constexpr UINT FirstColor = 400;
constexpr UINT SizeButton = 410;
constexpr UINT FirstSize = 420;
constexpr int ColorCellDip = 26;
constexpr int SizeCellDip = 108;

struct ColorChoice {
    Bgra8 color;
    const wchar_t* label;
};

constexpr ColorChoice Colors[]{
    {{45, 128, 248, 255}, L"橙色"}, {{255, 169, 99, 255}, L"蓝色"}, {{88, 86, 246, 255}, L"红色"},
    {{97, 205, 72, 255}, L"绿色"}, {{255, 255, 255, 255}, L"白色"}, {{25, 25, 26, 255}, L"黑色"}
};

struct SizeChoices {
    const wchar_t* label;
    std::array<int, 4> sizes;
    float scale;
};

/// Express each tool's stored size in the units visible on the output.
SizeChoices SizesFor(EditorAction action) {
    switch (action) {
    case EditorAction::Text: return {L"字号", {14, 18, 24, 32}, 6.f};
    case EditorAction::Number: return {L"直径", {20, 24, 32, 40}, 8.f};
    case EditorAction::Highlighter: return {L"线宽", {8, 12, 20, 32}, 4.f};
    case EditorAction::Mosaic: return {L"块大小", {6, 12, 20, 32}, 1.f};
    default: return {L"线宽", {2, 3, 5, 8}, 1.f};
    }
}

bool HasParameters(EditorAction action) noexcept {
    return action >= EditorAction::Rectangle && action <= EditorAction::Mosaic;
}

int DisplaySize(EditorAction action, AnnotationParameters options) {
    if (action == EditorAction::Mosaic) return static_cast<int>(options.mosaicBlock);
    return static_cast<int>(std::lround(options.width * SizesFor(action).scale));
}

/// Apply a color or size command to the next mark's parameters.
std::optional<AnnotationParameters> ChooseParameter(EditorAction action, AnnotationParameters options, UINT command) {
    if (!HasParameters(action)) return std::nullopt;
    if (action != EditorAction::Mosaic && command >= FirstColor && command < FirstColor + std::size(Colors)) {
        options.color = Colors[command - FirstColor].color;
        return options;
    }
    if (command < FirstSize || command >= FirstSize + 4) return std::nullopt;
    const auto spec = SizesFor(action);
    const auto size = spec.sizes[command - FirstSize];
    if (action == EditorAction::Mosaic) options.mosaicBlock = static_cast<unsigned>(size);
    else options.width = static_cast<float>(size) / spec.scale;
    return options;
}

std::vector<ContextMenuItem> SizeMenu(EditorAction action, AnnotationParameters options) {
    const auto spec = SizesFor(action);
    std::vector<ContextMenuItem> items;
    for (size_t i = 0; i < spec.sizes.size(); ++i) {
        const int size = spec.sizes[i];
        items.emplace_back(FirstSize + static_cast<UINT>(i), std::to_wstring(size) + L" px",
                           L"", true, DisplaySize(action, options) == size);
    }
    return items;
}

struct Button {
    ToolbarItemSpec spec;
    const wchar_t* title;
    const wchar_t* shortcut{};
};

constexpr Button Buttons[] = {
    {{EditorAction::Select, ButtonSize, 0, 90}, L"选区", L"V"},
    {{EditorAction::Rectangle, ButtonSize, 0, 75}, L"矩形", L"R"},
    {{EditorAction::Arrow, ButtonSize, 0, 74}, L"箭头", L"A"},
    {{EditorAction::Pen, ButtonSize, 0, 73}, L"画笔", L"P"},
    {{EditorAction::Mosaic, ButtonSize, 0, 72}, L"马赛克", L"M"},
    {{EditorAction::Text, ButtonSize, 0, 71}, L"文字", L"T"},
    {{EditorAction::Ellipse, ButtonSize, 0, 0}, L"椭圆", L"E"},
    {{EditorAction::Highlighter, ButtonSize, 0, 0}, L"荧光笔", L"H"},
    {{EditorAction::Number, ButtonSize, 0, 0}, L"序号", L"N"},
    {{EditorAction::Undo, ButtonSize, 1, 65}, L"撤销", L"Ctrl+Z"},
    {{EditorAction::Redo, ButtonSize, 1, 64}, L"重做", L"Ctrl+Y"},
    {{EditorAction::Pin, ButtonSize, 2, 78}, L"贴图"},
    {{EditorAction::Save, ButtonSize, 2, 85}, L"保存", L"Ctrl+S"},
    {{EditorAction::Copy, 65, 2, 100, ButtonSize}, L"复制", L"Ctrl+C / Enter"},
    {{EditorAction::QuickSave, ButtonSize, 2, 0}, L"快速保存", L"Ctrl+Shift+S"},
    {{EditorAction::Recognize, ButtonSize, 3, 68}, L"文字识别", L"Ctrl+Shift+O"},
    {{EditorAction::RecognizeCopy, ButtonSize, 3, 0}, L"识别并复制", L"Ctrl+Shift+T"},
    {{EditorAction::ScanCode, ButtonSize, 3, 0}, L"扫码"},
    {{EditorAction::Scroll, ButtonSize, 3, 0}, L"长截图"},
    {{EditorAction::Record, ButtonSize, 3, 0}, L"开始录屏（默认音源）"},
    {{EditorAction::RecordWithAudio, ButtonSize, 3, 0}, L"选择音源并录屏…"},
    {{EditorAction::NewPin, ButtonSize, 4, 0}, L"另存为新贴图"},
    {{EditorAction::CancelRecognition, ButtonSize, 4, 0}, L"取消识别"},
    {{EditorAction::Reselect, ButtonSize, 4, 0}, L"重新框选"},
    {{EditorAction::Close, ButtonSize, 4, 0}, L"关闭截图"}
};

constexpr std::array QuickActions{EditorAction::Reselect, EditorAction::Copy, EditorAction::Save, EditorAction::Pin};

/// Return the bounds only while a toolbar window is visible.
std::optional<RectPx> VisibleBounds(HWND window) noexcept {
    RECT rect{};
    if (!window || !IsWindowVisible(window) || !GetWindowRect(window, &rect)) return {};
    return RectPx{rect.left, rect.top, rect.right, rect.bottom};
}

/// Keep tooltip strings alive for the native tooltip control.
const auto& ButtonHints() {
    static const auto hints = [] {
        std::array<std::wstring, std::size(Buttons)> values;
        for (size_t i = 0; i < values.size(); ++i) {
            if (Buttons[i].shortcut) values[i] = std::wstring(Buttons[i].title) + L" (" + Buttons[i].shortcut + L")";
        }
        return values;
    }();
    return hints;
}

/// Find metadata for a layout action.
UINT ButtonId(EditorAction action) {
    const auto item = std::ranges::find_if(Buttons, [=](const Button& button) { return button.spec.action == action; });
    return FirstButton + static_cast<UINT>(item - std::begin(Buttons));
}

struct MonitorArea {
    RectPx work;
    UINT dpi{96};
};

/// Read the work area and effective DPI of the same monitor.
MonitorArea MonitorLayout(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return {};
    UINT dpi = 96;
    UINT vertical = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &vertical))) dpi = 96;
    return {{info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom}, dpi};
}

COLORREF GdiColor(unsigned color) {
    return RGB((color >> 16) & 255, (color >> 8) & 255, color & 255);
}

/// Paint a solid native background for toolbar and text controls.
void FillColor(HDC dc, const RECT& bounds, unsigned color) {
    SetDCBrushColor(dc, GdiColor(color));
    FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

HWND MakeControl(HWND parent, const wchar_t* type, const wchar_t* text, DWORD style, RectPx bounds, UINT id) {
    return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        bounds.left, bounds.top, bounds.Width(), bounds.Height(),
        parent, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
        reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE)), nullptr);
}

}

struct AnnotationToolbar::PaintState {
    winrt::com_ptr<ID2D1Factory> factory;
    winrt::com_ptr<ID2D1DCRenderTarget> target;
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::com_ptr<ID2D1StrokeStyle> stroke;
    winrt::com_ptr<IDWriteTextFormat> label;
    HBRUSH editBackground{CreateSolidBrush(GdiColor(Hover))};
    HFONT textFont{};

    ~PaintState() {
        if (textFont) DeleteObject(textFont);
        if (editBackground) DeleteObject(editBackground);
    }

    /// Recreate device-dependent objects if the DC target was lost.
    bool Prepare() {
        if (!factory) {
            if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.put()))) return false;
            const auto caps = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
            factory->CreateStrokeStyle(caps, nullptr, 0, stroke.put());
        }
        if (!label) {
            winrt::com_ptr<IDWriteFactory> text;
            if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                            reinterpret_cast<IUnknown**>(text.put_void())))) {
                text->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, 12.f, L"zh-CN", label.put());
                if (label) {
                    label->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    label->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                }
            }
        }
        if (!target) {
            const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
            if (FAILED(factory->CreateDCRenderTarget(&properties, target.put()))) return false;
            target->CreateSolidColorBrush(D2D1::ColorF(Text), brush.put());
        }
        return brush && label;
    }
};

AnnotationToolbar::AnnotationToolbar(HINSTANCE instance, HWND owner, std::function<void(EditorAction)> action,
                                     ParameterChanged parameterChanged)
    : instance_(instance), owner_(owner), action_(std::move(action)), parameterChanged_(std::move(parameterChanged)),
      paint_(std::make_unique<PaintState>()) {}

AnnotationToolbar::~AnnotationToolbar() { Close(); }

void AnnotationToolbar::Show(RectPx selection, bool editingPin, bool keepEditing) {
    const RECT bounds{selection.left, selection.top, selection.right, selection.bottom};
    const auto monitor = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
    const auto [work, dpi] = MonitorLayout(monitor);
    if (window_ && IsWindowVisible(window_) && selection == selectionScreen_ && monitor == monitor_ &&
        work == workArea_ && dpi == dpi_ && editingPin == editingPin_ && keepEditing == keepEditing_) {
        if (parametersDirty_) LayoutAuxiliary(selection);
        return;
    }
    std::array<ToolbarItemSpec, std::size(Buttons)> specs{};
    std::ranges::transform(Buttons, specs.begin(), &Button::spec);
    auto layout = ArrangeToolbar(work, selection, dpi, specs);
    if (layout.window.Empty()) {
        selectionScreen_ = {};
        for (const auto panel : {quickWindow_, optionsWindow_, window_}) {
            if (panel) ShowWindow(panel, SW_HIDE);
        }
        return;
    }
    const auto previous = ScreenBounds();
    const auto rect = layout.window;
    const bool resized = !window_ || rect.Width() != layout_.window.Width() ||
        rect.Height() != layout_.window.Height() || dpi_ != dpi;
    const bool relayout = resized || !previous || !layout_.SameControls(layout);
    const bool buttonLabelsChanged = editingPin_ != editingPin || keepEditing_ != keepEditing;
    dpi_ = dpi;
    monitor_ = monitor;
    workArea_ = work;
    editingPin_ = editingPin;
    keepEditing_ = keepEditing;
    layout_ = std::move(layout);

    if (!window_) {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = WindowProc;
        windowClass.hInstance = instance_;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.lpszClassName = ToolbarClass;
        RegisterClassW(&windowClass);
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            ToolbarClass, L"截图标注", WS_POPUP | WS_CLIPCHILDREN, rect.left, rect.top, rect.Width(), rect.Height(),
            owner_, nullptr, instance_, this);
        if (!window_) return;
        tooltip_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            window_, nullptr, instance_, nullptr);
    }
    if (relayout || buttonLabelsChanged) {
        for (EditorAction action : layout_.overflow) {
            if (const auto item = GetDlgItem(window_, ButtonId(action)); item && IsWindowVisible(item)) {
                if (hovered_ == item) hovered_ = nullptr;
                ShowWindow(item, SW_HIDE);
            }
        }
        for (const auto& item : layout_.direct) {
            const auto id = ButtonId(item.action);
            const auto& info = Buttons[id - FirstButton];
            const auto title = item.action == EditorAction::Pin && editingPin_ ? L"应用" : info.title;
            const auto& hint = ButtonHints()[id - FirstButton];
            const auto tooltip = item.action == EditorAction::Copy
                ? keepEditing_ ? L"复制并继续编辑 (Ctrl+C / Enter)" : L"复制并结束截图 (Ctrl+C / Enter)"
                : hint.empty() ? title : hint.c_str();
            if (const auto control = PlaceButton(window_, id, title, tooltip, item.bounds);
                control && (IsWindowEnabled(control) != FALSE) != ActionEnabled(item.action)) {
                EnableWindow(control, ActionEnabled(item.action));
            }
        }
        if (!layout_.more.Empty()) PlaceButton(window_, MoreButton, L"更多操作", L"更多操作", layout_.more);
        else if (const auto more = GetDlgItem(window_, MoreButton); more && IsWindowVisible(more)) ShowWindow(more, SW_HIDE);
    }
    if (resized) {
        const int radius = 2 * ToPixels(PanelRadius, dpi_);
        const auto clip = CreateRoundRectRgn(0, 0, rect.Width() + 1, rect.Height() + 1, radius, radius);
        if (clip && !SetWindowRgn(window_, clip, FALSE)) DeleteObject(clip);
    }
    selectionScreen_ = selection;
    if (!previous || *previous != rect) {
        const UINT flags = SWP_NOACTIVATE | SWP_NOOWNERZORDER | (previous ? SWP_NOZORDER : SWP_SHOWWINDOW) |
            (resized ? 0 : SWP_NOSIZE);
        if (!SetWindowPos(window_, HWND_TOPMOST, rect.left, rect.top, rect.Width(), rect.Height(), flags)) {
            selectionScreen_ = {};
        }
    }
    if (relayout) InvalidateRect(window_, nullptr, FALSE);
    if (resized) parametersDirty_ = true;
    LayoutAuxiliary(selection, resized || buttonLabelsChanged);
}

void AnnotationToolbar::FollowSelection(RectPx selection) {
    if (!window_ || selection.Empty() || selection == selectionScreen_) return;
    const RECT bounds{selection.left, selection.top, selection.right, selection.bottom};
    const auto monitor = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
    if (monitor != monitor_ || !IsWindowVisible(window_)) {
        Show(selection, editingPin_, keepEditing_);
        return;
    }

    // Keep the client layout, window region and stacking order during a same-monitor move.
    const PointPx size{layout_.window.Width(), layout_.window.Height()};
    const auto position = PlaceToolbar(workArea_, selection, size, dpi_);
    const auto current = ScreenBounds();
    if (!current || position.Empty()) return;
    if (*current != position && !SetWindowPos(window_, nullptr, position.left, position.top, 0, 0,
        SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER | SWP_NOSIZE)) return;
    layout_.window = position;
    selectionScreen_ = selection;
    LayoutAuxiliary(selection);
}

void AnnotationToolbar::SetParameters(EditorAction tool, AnnotationParameters parameters) noexcept {
    if (parameterTool_ == tool && parameters_ == parameters) return;
    parameterTool_ = tool;
    const auto previousColor = parameters_.color;
    parameters_ = parameters;
    parametersDirty_ = true;
    if (!optionsWindow_ || previousColor == parameters_.color) return;
    for (size_t i = 0; i < std::size(Colors); ++i) {
        if (Colors[i].color != previousColor && Colors[i].color != parameters_.color) continue;
        if (const auto button = GetDlgItem(optionsWindow_, FirstColor + static_cast<UINT>(i))) {
            InvalidateRect(button, nullptr, FALSE);
        }
    }
}

void AnnotationToolbar::SetActive(EditorAction action) {
    if (active_ == action) return;
    const auto previous = active_;
    active_ = action;
    if (!window_) return;
    for (const auto id : {ButtonId(previous), ButtonId(action), MoreButton}) {
        if (const auto item = GetDlgItem(window_, id)) InvalidateRect(item, nullptr, FALSE);
    }
}

bool AnnotationToolbar::ActionEnabled(EditorAction action) const noexcept {
    if (action == EditorAction::Reselect) return !editingPin_;
    return action == EditorAction::Undo ? canUndo_ : action == EditorAction::Redo ? canRedo_ : true;
}

void AnnotationToolbar::SetHistoryAvailability(bool undo, bool redo) {
    if (undo == canUndo_ && redo == canRedo_) return;
    canUndo_ = undo;
    canRedo_ = redo;
    if (!window_) return;
    for (const auto action : {EditorAction::Undo, EditorAction::Redo}) {
        if (const auto control = GetDlgItem(window_, ButtonId(action));
            control && (IsWindowEnabled(control) != FALSE) != ActionEnabled(action)) {
            EnableWindow(control, ActionEnabled(action));
            InvalidateRect(control, nullptr, FALSE);
        }
    }
}

std::optional<RectPx> AnnotationToolbar::ScreenBounds() const noexcept {
    return VisibleBounds(window_);
}

std::array<RectPx, 2> AnnotationToolbar::AuxiliaryBounds() const noexcept {
    return {VisibleBounds(quickWindow_).value_or(RectPx{}), VisibleBounds(optionsWindow_).value_or(RectPx{})};
}

/// Position a separate panel without touching the main button surface.
bool AnnotationToolbar::PlaceAuxiliary(HWND& panel, const wchar_t* title, RectPx bounds) {
    const auto previous = VisibleBounds(panel);
    if (bounds.Empty()) {
        if (previous) ShowWindow(panel, SW_HIDE);
        return false;
    }
    if (!panel) {
        panel = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
            ToolbarClass, title, WS_POPUP | WS_CLIPCHILDREN, bounds.left, bounds.top, bounds.Width(), bounds.Height(),
            window_, nullptr, instance_, this);
        if (!panel) return false;
    }
    const bool resized = !previous || previous->Width() != bounds.Width() || previous->Height() != bounds.Height();
    if (resized) {
        const int radius = 2 * ToPixels(PanelRadius, dpi_);
        const auto region = CreateRoundRectRgn(0, 0, bounds.Width() + 1, bounds.Height() + 1, radius, radius);
        if (region && !SetWindowRgn(panel, region, FALSE)) DeleteObject(region);
    }
    if (!previous || *previous != bounds) {
        SetWindowPos(panel, HWND_TOPMOST, bounds.left, bounds.top, bounds.Width(), bounds.Height(),
            SWP_NOACTIVATE | SWP_NOOWNERZORDER | (previous ? SWP_NOZORDER : SWP_SHOWWINDOW) | (resized ? 0 : SWP_NOSIZE));
    }
    if (resized) InvalidateRect(panel, nullptr, FALSE);
    return resized;
}

/// Keep the parameter and quick-action panels attached to the current selection.
void AnnotationToolbar::LayoutAuxiliary(RectPx selection, bool updateQuick) {
    const int padding = ToPixels(4, dpi_);
    const int button = ToPixels(ButtonSize, dpi_);
    const int cell = ToPixels(ColorCellDip, dpi_);
    const int sizeWidth = ToPixels(SizeCellDip + 8, dpi_);
    const int samples = cell * static_cast<int>(std::size(Colors));
    const int height = button + 2 * padding;
    const auto quick = PlaceQuickActions(workArea_, selection,
        {2 * padding + button * static_cast<int>(QuickActions.size()), height}, layout_.window, dpi_);
    const bool quickChanged = PlaceAuxiliary(quickWindow_, L"选区快捷操作", quick);
    if (quickWindow_ && !quick.Empty() && (quickChanged || updateQuick)) {
        for (size_t i = 0; i < QuickActions.size(); ++i) {
            const auto action = QuickActions[i];
            const auto id = ButtonId(action);
            const auto& metadata = Buttons[id - FirstButton];
            const auto name = action == EditorAction::Pin && editingPin_ ? L"应用到贴图" : metadata.title;
            const auto hint = action == EditorAction::Copy
                ? keepEditing_ ? L"复制并继续编辑" : L"复制并结束截图" : name;
            const int x = padding + static_cast<int>(i) * button;
            if (const auto item = PlaceButton(quickWindow_, id, name, hint, {x, padding, x + button, padding + button});
                item && (IsWindowEnabled(item) != FALSE) != ActionEnabled(action)) {
                EnableWindow(item, ActionEnabled(action));
            }
        }
    }

    const auto options = HasParameters(parameterTool_) ? PlaceToolOptions(workArea_, selection,
        {2 * padding + samples + sizeWidth, height}, layout_.window, quick, dpi_) : RectPx{};
    const bool optionsChanged = PlaceAuxiliary(optionsWindow_, L"标注参数", options);
    if (optionsWindow_ && !options.Empty() && (optionsChanged || parametersDirty_)) {
        LayoutParameters({padding, padding, options.Width() - padding, options.Height() - padding});
    }
    parametersDirty_ = false;
}

void AnnotationToolbar::KeepAbove(std::span<const HWND> overlays) const {
    if (!window_ || textWindow_ || !IsWindowVisible(window_)) return;
    for (auto above = GetWindow(window_, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
        if (std::ranges::find(overlays, above) == overlays.end()) continue;
        SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        return;
    }
}

/// Create or reposition a native button with a runtime tooltip.
HWND AnnotationToolbar::PlaceButton(HWND parent, UINT id, const wchar_t* title, const wchar_t* hint, RectPx rect) {
    auto item = GetDlgItem(parent, id);
    const bool created = !item;
    if (created) {
        item = MakeControl(parent, L"BUTTON", title, BS_OWNERDRAW, rect, id);
        if (!item) return nullptr;
        SetWindowSubclass(item, ButtonProc, 1, reinterpret_cast<DWORD_PTR>(this));
    } else {
        wchar_t previousTitle[96]{};
        GetWindowTextW(item, previousTitle, static_cast<int>(std::size(previousTitle)));
        if (std::wstring_view(previousTitle) != title) SetWindowTextW(item, title);
        RECT previousBounds{};
        GetWindowRect(item, &previousBounds);
        MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&previousBounds), 2);
        const RectPx previous{previousBounds.left, previousBounds.top, previousBounds.right, previousBounds.bottom};
        if (previous != rect || !(GetWindowLongPtrW(item, GWL_STYLE) & WS_VISIBLE)) {
            SetWindowPos(item, nullptr, rect.left, rect.top, rect.Width(), rect.Height(),
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
        }
    }
    if (tooltip_) {
        TOOLINFOW tool{sizeof(tool)};
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = parent;
        tool.uId = reinterpret_cast<UINT_PTR>(item);
        tool.lpszText = const_cast<wchar_t*>(hint);
        SendMessageW(tooltip_, created ? TTM_ADDTOOLW : TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
    }
    return item;
}

/// Render the action in its current interaction state.
void AnnotationToolbar::DrawButton(const DRAWITEMSTRUCT& item) {
    if (item.CtlID == SizeButton || (item.CtlID >= FirstColor && item.CtlID < FirstColor + std::size(Colors))) {
        DrawParameter(item);
        return;
    }
    const bool menu = item.CtlID == MoreButton;
    if (!menu && (item.CtlID < FirstButton || item.CtlID >= FirstButton + std::size(Buttons))) return;
    const Button* info = menu ? nullptr : &Buttons[item.CtlID - FirstButton];
    const bool primary = info && info->spec.action == EditorAction::Copy;
    const bool active = menu ? std::ranges::find(layout_.overflow, active_) != layout_.overflow.end()
                             : info->spec.action == active_;
    const bool enabled = !(item.itemState & ODS_DISABLED);
    const bool pressed = enabled && (item.itemState & ODS_SELECTED);
    const bool hover = enabled && hovered_ == item.hwndItem;
    const unsigned fill = primary ? (pressed ? AccentPressed : hover ? AccentHover : Accent)
        : pressed ? Pressed : active ? Active : hover ? Hover : Panel;
    const unsigned ink = !enabled ? Muted : primary ? Shade : active ? Accent : Text;
    auto& paint = *paint_;
    if (!paint.Prepare() || FAILED(paint.target->BindDC(item.hDC, &item.rcItem))) {
        FillColor(item.hDC, item.rcItem, fill);
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, GdiColor(ink));
        const wchar_t* title = menu ? L"⋯"
            : editingPin_ && info->spec.action == EditorAction::Pin ? L"应用" : info->title;
        RECT bounds = item.rcItem;
        DrawTextW(item.hDC, title, -1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    const auto target = paint.target.get();
    const auto brush = paint.brush.get();
    const float scale = static_cast<float>(dpi_) / 96;
    const float w = static_cast<float>(item.rcItem.right - item.rcItem.left) / scale;
    const float h = static_cast<float>(item.rcItem.bottom - item.rcItem.top) / scale;
    const float icon = std::min({18.f, w, h});
    const bool showCopyLabel = primary && w >= 60.f;
    target->BeginDraw();
    target->Clear(D2D1::ColorF(Panel));
    target->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
    brush->SetColor(D2D1::ColorF(fill));
    target->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, w, h), 6, 6), brush);
    brush->SetColor(D2D1::ColorF(ink));
    DrawToolbarIcon(*target, *brush, paint.stroke.get(), menu ? std::nullopt : std::optional{info->spec.action},
                    D2D1::Point2F(showCopyLabel ? 9.f : (w - icon) / 2, (h - icon) / 2), icon / 18);
    if (showCopyLabel) {
        target->DrawText(L"复制", 2, paint.label.get(), D2D1::RectF(31, 0, w - 3, h), brush,
                         D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    if (FAILED(target->EndDraw())) {
        paint.brush = nullptr;
        paint.target = nullptr;
    }
}

/// Display the overflow menu beside its button or at a toolbar right-click.
void AnnotationToolbar::OpenMenu(std::optional<PointPx> anchor) {
    const auto bounds = ScreenBounds();
    if (!bounds || textWindow_ || layout_.overflow.empty()) return;
    std::vector<ContextMenuItem> items;
    int previousGroup = -1;
    for (auto action : layout_.overflow) {
        if ((action == EditorAction::NewPin && !editingPin_) ||
            (editingPin_ && (action == EditorAction::Scroll || action == EditorAction::Record ||
                             action == EditorAction::RecordWithAudio || action == EditorAction::Reselect)) ||
            (action == EditorAction::CancelRecognition && !recognitionPending_)) continue;
        const auto id = ButtonId(action);
        const auto& item = Buttons[id - FirstButton];
        if (previousGroup >= 0 && previousGroup != item.spec.group) items.emplace_back();
        previousGroup = item.spec.group;
        const auto title = editingPin_ && action == EditorAction::Pin ? L"应用到贴图"
            : action == EditorAction::Copy ? keepEditing_ ? L"复制并继续编辑" : L"复制并结束截图"
            : item.title;
        items.emplace_back(id, title, item.shortcut ? item.shortcut : L"", ActionEnabled(action), action == active_);
    }
    if (HasParameters(parameterTool_) && (!VisibleBounds(optionsWindow_) || anchor)) {
        ContextMenuItem settings{0, L"工具参数"};
        if (parameterTool_ != EditorAction::Mosaic) {
            ContextMenuItem colors{0, L"颜色"};
            for (size_t i = 0; i < std::size(Colors); ++i) {
                colors.children.emplace_back(FirstColor + static_cast<UINT>(i), Colors[i].label,
                                             L"", true, parameters_.color == Colors[i].color);
            }
            settings.children.push_back(std::move(colors));
        }
        ContextMenuItem sizes{0, SizesFor(parameterTool_).label};
        sizes.children = SizeMenu(parameterTool_, parameters_);
        settings.children.push_back(std::move(sizes));
        if (!items.empty()) items.emplace_back();
        items.push_back(std::move(settings));
    }
    const auto button = Offset(layout_.more, bounds->left, bounds->top);
    const auto foreground = GetForegroundWindow();
    const HWND menuOwner = foreground && GetWindowThreadProcessId(foreground, nullptr) == GetCurrentThreadId()
        ? foreground : window_;
    // The native menu can process messages that close the owning screenshot session.
    const auto action = action_;
    const auto changed = parameterChanged_;
    const auto active = parameterTool_;
    const auto parameters = parameters_;
    const auto id = anchor ? ShowContextMenu(menuOwner, *anchor, items)
        : ShowContextMenu(menuOwner, {button.right, button.bottom}, items,
                          {TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_VERTICAL, button});
    if (const auto value = ChooseParameter(active, parameters, id)) changed(active, *value);
    else if (id >= FirstButton && id < FirstButton + std::size(Buttons)) action(Buttons[id - FirstButton].spec.action);
}

/// Position swatches and the active tool's size control.
void AnnotationToolbar::LayoutParameters(RectPx band) {
    const bool drawColors = parameterTool_ != EditorAction::Mosaic;
    const int cell = ToPixels(ColorCellDip, dpi_);
    for (size_t i = 0; i < std::size(Colors); ++i) {
        const auto id = FirstColor + static_cast<UINT>(i);
        if (drawColors) {
            const int x = band.left + static_cast<int>(i) * cell;
            PlaceButton(optionsWindow_, id, Colors[i].label, Colors[i].label, {x, band.top, x + cell, band.bottom});
        } else if (const auto item = GetDlgItem(optionsWindow_, id); item && IsWindowVisible(item)) {
            if (hovered_ == item) hovered_ = nullptr;
            ShowWindow(item, SW_HIDE);
        }
    }
    const auto label = std::wstring(SizesFor(parameterTool_).label) + L"  " +
        std::to_wstring(DisplaySize(parameterTool_, parameters_)) + L" px";
    const int left = drawColors ? band.left + cell * static_cast<int>(std::size(Colors)) + ToPixels(7, dpi_) : band.left;
    PlaceButton(optionsWindow_, SizeButton, label.c_str(), L"调整当前工具大小", {left, band.top, band.right, band.bottom});
}

/// Paint the swatch itself and outline the currently selected color.
void AnnotationToolbar::DrawParameter(const DRAWITEMSTRUCT& item) {
    const auto dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    RECT bounds = item.rcItem;
    const bool hover = hovered_ == item.hwndItem;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    FillColor(dc, bounds, pressed ? Pressed : hover ? Hover : Panel);
    if (item.CtlID == SizeButton) {
        wchar_t title[48]{};
        GetWindowTextW(item.hwndItem, title, static_cast<int>(std::size(title)));
        auto font = paint_->textFont ? static_cast<HGDIOBJ>(paint_->textFont) : GetStockObject(DEFAULT_GUI_FONT);
        SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GdiColor(Text));
        DrawTextW(dc, title, -1, &bounds, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
    } else {
        const auto color = Colors[item.CtlID - FirstColor].color;
        const bool chosen = color == parameters_.color;
        const LONG inset = ToPixels(5, dpi_);
        InflateRect(&bounds, -inset, -inset);
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCBrushColor(dc, RGB(color.red, color.green, color.blue));
        SetDCPenColor(dc, GdiColor(chosen ? Accent : Border));
        Ellipse(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
        if (chosen) {
            InflateRect(&bounds, -1, -1);
            SelectObject(dc, GetStockObject(NULL_BRUSH));
            Ellipse(dc, bounds.left, bounds.top, bounds.right, bounds.bottom);
        }
    }
    RestoreDC(dc, saved);
}

void AnnotationToolbar::OpenSizeMenu() {
    RECT bounds{};
    if (!GetWindowRect(GetDlgItem(optionsWindow_, SizeButton), &bounds)) return;
    const auto active = parameterTool_;
    const auto parameters = parameters_;
    const auto changed = parameterChanged_;
    const auto items = SizeMenu(active, parameters);
    const auto foreground = GetForegroundWindow();
    const HWND owner = foreground && GetWindowThreadProcessId(foreground, nullptr) == GetCurrentThreadId()
        ? foreground : window_;
    const auto command = ShowContextMenu(owner, {bounds.right, bounds.bottom}, items,
        {TPM_RIGHTALIGN | TPM_VERTICAL, RectPx{bounds.left, bounds.top, bounds.right, bounds.bottom}});
    if (const auto value = ChooseParameter(active, parameters, command)) changed(active, *value);
}

/// Paint the rounded panel and visual gaps between button groups.
void AnnotationToolbar::DrawBackground(HWND window) {
    PAINTSTRUCT paint{};
    const HDC dc = BeginPaint(window, &paint);
    RECT rect{};
    GetClientRect(window, &rect);
    FillColor(dc, rect, Panel);
    const int diameter = 2 * ToPixels(PanelRadius, dpi_);
    SetDCPenColor(dc, GdiColor(Border));
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    const auto brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, 0, 0, rect.right, rect.bottom, diameter, diameter);
    SelectObject(dc, brush);
    SelectObject(dc, pen);
    if (window == window_) {
        const int inset = ToPixels(12, dpi_);
        for (int x : layout_.dividers) {
            FillColor(dc, {x, inset, x + 1, rect.bottom - inset}, Border);
        }
    }
    EndPaint(window, &paint);
}

void AnnotationToolbar::ShowText(PointPx anchor, std::function<void(std::wstring)> submit, std::wstring initial) {
    if (textWindow_) return;
    const auto [work, dpi] = MonitorLayout(MonitorFromPoint({anchor.x, anchor.y}, MONITOR_DEFAULTTONEAREST));
    if (work.Empty()) return;
    textDpi_ = dpi;
    submit_ = std::move(submit);
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = TextProc;
    windowClass.hInstance = instance_;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = TextClass;
    RegisterClassW(&windowClass);

    constexpr DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    constexpr DWORD exStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    RECT outer{0, 0, ToPixels(356, dpi), ToPixels(66, dpi)};
    AdjustWindowRectExForDpi(&outer, style, FALSE, exStyle, dpi);
    const int width = std::min<int>(outer.right - outer.left, work.Width());
    const int height = std::min<int>(outer.bottom - outer.top, work.Height());
    const int x = std::clamp(anchor.x, work.left, work.right - width);
    const int y = std::clamp(anchor.y, work.top, work.bottom - height);
    textWindow_ = CreateWindowExW(exStyle, TextClass, initial.empty() ? L"添加文字" : L"编辑文字",
        style, x, y, width, height, owner_, nullptr, instance_, this);
    if (textWindow_) {
        if (!initial.empty()) {
            SetWindowTextW(edit_, initial.c_str());
            SetDlgItemTextW(textWindow_, IDOK, L"应用");
            SendMessageW(edit_, EM_SETSEL, 0, -1);
        }
        ShowWindow(textWindow_, SW_SHOW);
        SetForegroundWindow(textWindow_);
        SetFocus(edit_);
    }
}

void AnnotationToolbar::Close() noexcept {
    if (textWindow_) DestroyWindow(textWindow_);
    if (tooltip_) DestroyWindow(tooltip_);
    if (optionsWindow_) DestroyWindow(optionsWindow_);
    if (quickWindow_) DestroyWindow(quickWindow_);
    if (window_) DestroyWindow(window_);
    optionsWindow_ = quickWindow_ = tooltip_ = nullptr;
    hovered_ = nullptr;
    window_ = nullptr;
    submit_ = {};
}

/// Track pointer entry and exit without changing the button's native click behavior.
LRESULT CALLBACK AnnotationToolbar::ButtonProc(HWND button, UINT message, WPARAM wParam, LPARAM lParam,
                                                UINT_PTR id, DWORD_PTR data) {
    auto& self = *reinterpret_cast<AnnotationToolbar*>(data);
    if (message == WM_SETCURSOR && IsWindowEnabled(button)) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    }
    if (message == WM_MOUSEMOVE && self.hovered_ != button) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, button, 0};
        TrackMouseEvent(&track);
        if (self.hovered_) InvalidateRect(self.hovered_, nullptr, FALSE);
        self.hovered_ = button;
        InvalidateRect(button, nullptr, FALSE);
    }
    if ((message == WM_MOUSELEAVE || message == WM_NCDESTROY || (message == WM_ENABLE && !wParam)) &&
        self.hovered_ == button) {
        self.hovered_ = nullptr;
        InvalidateRect(button, nullptr, FALSE);
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(button, ButtonProc, id);
    return DefSubclassProc(button, message, wParam, lParam);
}

LRESULT CALLBACK AnnotationToolbar::WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    const auto self = reinterpret_cast<AnnotationToolbar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    switch (message) {
    case WM_PAINT: self->DrawBackground(window); return 0;
    case WM_DRAWITEM: self->DrawButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam)); return TRUE;
    case WM_CONTEXTMENU: self->OpenMenu(ContextMenuPoint(window, lParam)); return 0;
    case WM_COMMAND: {
        const UINT id = LOWORD(wParam);
        if (HIWORD(wParam) != BN_CLICKED || !lParam) break;
        if (id == MoreButton) self->OpenMenu();
        else if (id == SizeButton) self->OpenSizeMenu();
        else if (id >= FirstColor && id < FirstColor + std::size(Colors)) {
            if (const auto value = ChooseParameter(self->parameterTool_, self->parameters_, id)) {
                self->parameterChanged_(self->parameterTool_, *value);
            }
        } else if (id >= FirstButton && id < FirstButton + std::size(Buttons)) {
            self->action_(Buttons[id - FirstButton].spec.action);
        }
        return 0;
    }
    default: break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

/// Scale the native text controls in place, keeping the edit and its IME context.
void AnnotationToolbar::LayoutTextControls(HWND window) {
    const auto px = [dpi = textDpi_](int dip) { return ToPixels(dip, dpi); };
    RECT client{};
    GetClientRect(window, &client);
    const int buttonRight = std::max(px(12) + 2, static_cast<int>(client.right) - px(12));
    const int buttonLeft = std::max(px(12) + 1, buttonRight - px(64));
    const auto add = GetDlgItem(window, IDOK);
    MoveWindow(edit_, px(12), px(16), std::max(1, buttonLeft - px(20)), px(30), TRUE);
    MoveWindow(add, buttonLeft, px(16), buttonRight - buttonLeft, px(30), TRUE);
    const auto font = CreateFontW(-px(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    if (font) {
        SendMessageW(edit_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        SendMessageW(add, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (paint_->textFont) DeleteObject(paint_->textFont);
        paint_->textFont = font;
    }
    SendMessageW(edit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(6), px(6)));
}

LRESULT CALLBACK AnnotationToolbar::TextProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<AnnotationToolbar*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self && message == WM_CREATE) {
        self->edit_ = MakeControl(window, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, {}, 0);
        const auto add = MakeControl(window, L"BUTTON", L"添加", WS_TABSTOP | BS_DEFPUSHBUTTON, {}, IDOK);
        if (!self->edit_ || !add) return -1;
        self->LayoutTextControls(window);
        SendMessageW(self->edit_, EM_SETLIMITTEXT, 512, 0);
        InstallEditContextMenu(self->edit_);
        SetWindowSubclass(self->edit_, [](HWND item, UINT msg, WPARAM key, LPARAM data, UINT_PTR, DWORD_PTR) -> LRESULT {
            if (msg == WM_KEYDOWN && (key == VK_RETURN || key == VK_ESCAPE)) {
                if (const HIMC input = ImmGetContext(item)) {
                    const LONG composition = ImmGetCompositionStringW(input, GCS_COMPSTR, nullptr, 0);
                    ImmReleaseContext(item, input);
                    if (composition > 0) return DefSubclassProc(item, msg, key, data);
                }
                PostMessageW(GetParent(item), WM_COMMAND, key == VK_RETURN ? IDOK : IDCANCEL, 0);
                return 0;
            }
            return DefSubclassProc(item, msg, key, data);
        }, 1, 0);
        return 0;
    }
    if (self && message == WM_DPICHANGED) {
        const auto suggested = *reinterpret_cast<const RECT*>(lParam);
        const auto monitor = MonitorFromRect(&suggested, MONITOR_DEFAULTTONEAREST);
        const auto [work, dpi] = MonitorLayout(monitor);
        self->textDpi_ = dpi;
        if (!work.Empty()) {
            const int width = std::min<int>(suggested.right - suggested.left, work.Width());
            const int height = std::min<int>(suggested.bottom - suggested.top, work.Height());
            const int x = std::clamp(static_cast<int>(suggested.left), work.left, work.right - width);
            const int y = std::clamp(static_cast<int>(suggested.top), work.top, work.bottom - height);
            SetWindowPos(window, nullptr, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
        }
        self->LayoutTextControls(window);
        return 0;
    }
    if (self && message == WM_CTLCOLOREDIT && self->paint_->editBackground) {
        const auto dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, GdiColor(Text));
        SetBkColor(dc, GdiColor(Hover));
        return reinterpret_cast<LRESULT>(self->paint_->editBackground);
    }
    if (self && message == WM_ERASEBKGND) {
        RECT rect{};
        GetClientRect(window, &rect);
        FillColor(reinterpret_cast<HDC>(wParam), rect, Panel);
        return TRUE;
    }
    if (self && (message == WM_CLOSE || (message == WM_COMMAND &&
                                        (LOWORD(wParam) == IDOK || LOWORD(wParam) == IDCANCEL)))) {
        std::wstring text;
        if (message == WM_COMMAND && LOWORD(wParam) == IDOK) {
            const auto length = GetWindowTextLengthW(self->edit_);
            text.resize(static_cast<size_t>(length) + 1);
            text.resize(static_cast<size_t>(GetWindowTextW(self->edit_, text.data(), length + 1)));
        }
        auto submit = std::move(self->submit_);
        DestroyWindow(window);
        if (submit) submit(std::move(text));
        return 0;
    }
    if (self && message == WM_NCDESTROY) {
        self->textWindow_ = nullptr;
        self->edit_ = nullptr;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
