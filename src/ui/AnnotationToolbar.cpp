#include "ui/AnnotationToolbar.h"
#include "ui/CaptureUiStyle.h"
#include "ui/ContextMenu.h"
#include "ui/ToolbarIcons.h"

#include <commctrl.h>
#include <commdlg.h>
#include <windowsx.h>
#include <imm.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>

namespace screenshot {
namespace {
using namespace capture_ui;

constexpr wchar_t ToolbarClass[] = L"ScreenshotTool.Toolbar";
constexpr wchar_t TextClass[] = L"ScreenshotTool.TextInput";
constexpr UINT FirstButton = 200;
constexpr UINT MoreButton = 199;
constexpr UINT FirstColor = 400;
constexpr UINT SizeButton = 410;
constexpr UINT StrokeButton = 411;
constexpr UINT ArrowButton = 412;
constexpr UINT CustomColorButton = 413;
constexpr UINT FirstPattern = 430;
constexpr UINT FirstArrow = 440;
constexpr UINT RectangleChoice = 450, EllipseChoice = 451;
constexpr UINT FirstCaptureOption = 500;
constexpr UINT RadiusOption = FirstCaptureOption;
constexpr UINT AspectOption = FirstCaptureOption + 1;
constexpr UINT ShadowOption = FirstCaptureOption + 2;
constexpr UINT BorderOption = FirstCaptureOption + 3;
constexpr UINT AdjustmentSlider = 520;
constexpr UINT AdjustmentDecrease = 521;
constexpr UINT AdjustmentIncrease = 522;
constexpr UINT ShadowTab = 523;
constexpr UINT BorderTab = 524;
constexpr UINT RememberAppearance = 525;
constexpr UINT FirstBorderColor = 526;
constexpr UINT DeferredToolbarMenu = WM_APP + 12;
constexpr int ColorCellDip = 25;
constexpr int ShapeCellDip = 38;
constexpr int SizeCellDip = 65;
constexpr int PreviewCellDip = 65;
constexpr int MosaicSliderDip = 120;
constexpr unsigned MosaicMinimum = 4;
constexpr unsigned MosaicMaximum = 48;
constexpr std::array PatternNames{L"实线", L"虚线", L"点线"};
constexpr std::array ArrowNames{L"单向箭头", L"反向箭头", L"双向箭头"};
static_assert(PatternNames.size() == ArrowNames.size());

bool IsParameterDropdown(UINT control) noexcept {
    return control == StrokeButton || control == ArrowButton;
}

constexpr struct {
    const wchar_t* label;
    ToolbarGlyph icon;
} CaptureOptions[]{
    {L"圆角截图", ToolbarGlyph::RoundedCorner},
    {L"纵横比", ToolbarGlyph::Ratio},
    {L"阴影", ToolbarGlyph::Layers},
    {L"截图边框", ToolbarGlyph::Square}
};

struct ColorChoice {
    Bgra8 color;
    const wchar_t* label;
};

constexpr ColorChoice Colors[]{
    {{45, 128, 248, 255}, L"橙色"}, {{255, 169, 99, 255}, L"蓝色"}, {{88, 86, 246, 255}, L"红色"},
    {{97, 205, 72, 255}, L"绿色"}, {{72, 196, 251, 255}, L"金色"},
    {{255, 255, 255, 255}, L"白色"}, {{25, 25, 26, 255}, L"黑色"}
};

struct SizeChoices {
    const wchar_t* label;
    float scale;
    int minimum{1};
    int maximum{40};
    int step{1};
};

/// Express each tool's stored size in the units visible on the output.
SizeChoices SizesFor(EditorAction action) {
    switch (action) {
    case EditorAction::Text: return {L"字号", 6.f, 14, 72, 2};
    case EditorAction::Number: return {L"直径", 8.f, 20, 80, 2};
    case EditorAction::Highlighter: return {L"线宽", 4.f, 4, 64, 2};
    case EditorAction::Mosaic: return {L"块大小", 1.f, MosaicMinimum, MosaicMaximum};
    default: return {L"线宽", 1.f};
    }
}

bool HasParameters(EditorAction action) noexcept {
    return action >= EditorAction::Rectangle && action <= EditorAction::Mosaic;
}

/// Determine which tools can choose a line pattern.
bool HasStroke(EditorAction action) noexcept {
    return action == EditorAction::Rectangle || action == EditorAction::Ellipse ||
           action == EditorAction::Pen || action == EditorAction::Arrow;
}

bool IsShape(EditorAction action) noexcept {
    return action == EditorAction::Rectangle || action == EditorAction::Ellipse;
}

int ParameterWidth(EditorAction action) noexcept {
    if (!HasParameters(action)) return 0;
    if (action == EditorAction::Mosaic) return SizeCellDip + MosaicSliderDip;
    return SizeCellDip + ColorCellDip * (static_cast<int>(std::size(Colors)) + 1) +
        (static_cast<int>(HasStroke(action)) + (action == EditorAction::Arrow)) * PreviewCellDip +
        (IsShape(action) ? 2 * ShapeCellDip : 0);
}

/// Match menu command IDs to the current checked choice.
std::vector<ContextMenuItem> StyleMenu(UINT first, std::span<const wchar_t* const> names, size_t selected) {
    std::vector<ContextMenuItem> items;
    for (size_t i = 0; i < names.size(); ++i) {
        items.emplace_back(first + static_cast<UINT>(i), names[i], L"", true, i == selected);
    }
    return items;
}

std::vector<ContextMenuItem> StrokeMenu(StrokePattern selected) {
    auto items = StyleMenu(FirstPattern, PatternNames, static_cast<size_t>(selected));
    for (size_t i = 0; i < items.size(); ++i) items[i].strokeSample = static_cast<StrokePattern>(i);
    return items;
}

std::vector<ContextMenuItem> ArrowMenu(ArrowEnds selected) {
    auto items = StyleMenu(FirstArrow, ArrowNames, static_cast<size_t>(selected));
    for (size_t i = 0; i < items.size(); ++i) items[i].sampleIcon = ArrowIcon(static_cast<ArrowEnds>(i));
    return items;
}

std::vector<ContextMenuItem> ShapeMenu(EditorAction selected) {
    std::vector<ContextMenuItem> items{
        {RectangleChoice, L"矩形", {}, true, selected == EditorAction::Rectangle},
        {EllipseChoice, L"椭圆", {}, true, selected == EditorAction::Ellipse}};
    items[0].sampleIcon = ToolbarGlyph::Square;
    items[1].sampleIcon = ToolbarGlyph::Circle;
    return items;
}

int DisplaySize(EditorAction action, AnnotationParameters options) {
    if (action == EditorAction::Mosaic) return static_cast<int>(options.mosaicBlock);
    return static_cast<int>(std::lround(options.width * SizesFor(action).scale));
}

std::wstring PixelValue(int size) {
    return std::to_wstring(size) + L" px";
}

AnnotationParameters WithDisplaySize(EditorAction action, AnnotationParameters options, int size) {
    if (action == EditorAction::Mosaic) options.mosaicBlock = static_cast<unsigned>(size);
    else options.width = static_cast<float>(size) / SizesFor(action).scale;
    return options;
}

/// Apply a discrete choice to the active annotation parameters.
std::optional<AnnotationParameters> ChooseParameter(EditorAction action, AnnotationParameters options, UINT command) {
    if (!HasParameters(action)) return std::nullopt;
    if (action != EditorAction::Mosaic && command >= FirstColor && command < FirstColor + std::size(Colors)) {
        options.color = Colors[command - FirstColor].color;
        return options;
    }
    if (HasStroke(action) && command >= FirstPattern && command < FirstPattern + PatternNames.size()) {
        options.stroke = static_cast<StrokePattern>(command - FirstPattern);
        return options;
    }
    if (action == EditorAction::Arrow && command >= FirstArrow && command < FirstArrow + ArrowNames.size()) {
        options.arrowEnds = static_cast<ArrowEnds>(command - FirstArrow);
        return options;
    }
    return std::nullopt;
}

struct Button {
    ToolbarItemSpec spec;
    const wchar_t* title;
    const wchar_t* shortcut{};
};

constexpr Button Buttons[] = {
    {{EditorAction::Rectangle, ButtonSize, 0, 75}, L"形状"},
    {{EditorAction::Arrow, ButtonSize, 0, 74}, L"箭头", L"Shift+A"},
    {{EditorAction::Number, ButtonSize, 0, 44}, L"序号", L"N"},
    {{EditorAction::Pen, ButtonSize, 0, 73}, L"画笔", L"P"},
    {{EditorAction::Highlighter, ButtonSize, 0, 45}, L"荧光笔", L"H"},
    {{EditorAction::Mosaic, ButtonSize, 0, 72}, L"马赛克", L"M"},
    {{EditorAction::Text, ButtonSize, 0, 71}, L"文字", L"T"},
    {{EditorAction::Undo, ButtonSize, 1, 65}, L"撤销", L"Ctrl+Z"},
    {{EditorAction::Redo, ButtonSize, 1, 64}, L"重做", L"Ctrl+Y"},
    {{EditorAction::Recognize, ButtonSize, 2, 68}, L"文字识别", L"Ctrl+Shift+O"},
    {{EditorAction::Scroll, ButtonSize, 2, 41}, L"长截图"},
    {{EditorAction::Record, ButtonSize, 2, 40}, L"开始录屏（默认音源）"},
    {{EditorAction::RecognizeCopy, ButtonSize, 2, 0}, L"识别并复制", L"Ctrl+Shift+T"},
    {{EditorAction::ScanCode, ButtonSize, 2, 0}, L"扫码"},
    {{EditorAction::RecordWithAudio, ButtonSize, 2, 0}, L"录屏选项…"},
    {{EditorAction::Close, ButtonSize, 3, 51}, L"关闭截图"},
    {{EditorAction::Pin, ButtonSize, 3, 78}, L"贴图", L"Ctrl+T"},
    {{EditorAction::Save, ButtonSize, 3, 85}, L"保存", L"Ctrl+S"},
    {{EditorAction::Copy, ButtonSize, 3, 100}, L"复制", L"Ctrl+C / Enter"},
    {{EditorAction::QuickSave, ButtonSize, 3, 0}, L"快速保存", L"Ctrl+Shift+S"},
    {{EditorAction::NewPin, ButtonSize, 3, 0}, L"另存为新贴图"},
    {{EditorAction::Reselect, ButtonSize, 4, 0}, L"重新框选"},
    {{EditorAction::CancelRecognition, ButtonSize, 4, 0}, L"取消识别"},
    {{EditorAction::CopyRecognizedText, 96, 0, 100, ButtonSize}, L"复制文字", L"Ctrl+C / Enter"},
    {{EditorAction::SelectRecognizedText, 65, 0, 70, ButtonSize}, L"全选", L"Ctrl+A"},
    {{EditorAction::ViewRecognizedText, 96, 0, 60, ButtonSize}, L"查看全文"},
    {{EditorAction::ExitRecognition, 96, 1, 90, ButtonSize}, L"返回标注", L"Esc"}
};

constexpr size_t RecognitionButtonCount = 4;

/// Return the bounds only while a toolbar window is visible.
std::optional<RectPx> VisibleBounds(HWND window) noexcept {
    RECT rect{};
    if (!window || !IsWindowVisible(window) || !GetWindowRect(window, &rect)) return {};
    return RectPx{rect.left, rect.top, rect.right, rect.bottom};
}

/// Leave a gap on either side when Windows positions a menu above or below the toolbar.
UINT ShowToolbarMenu(HWND owner, RectPx toolbar, int x, UINT alignment, unsigned dpi,
                     std::span<const ContextMenuItem> items, bool above = false) {
    const int gap = ToPixels(6, dpi);
    toolbar.top -= gap;
    toolbar.bottom += gap;
    return ShowContextMenu(owner, {x, above ? toolbar.top : toolbar.bottom}, items,
        {alignment | (above ? TPM_BOTTOMALIGN : TPM_TOPALIGN) | TPM_VERTICAL | TPM_NOANIMATION, toolbar});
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
    if (action == EditorAction::Ellipse) action = EditorAction::Rectangle;
    const auto item = std::ranges::find_if(Buttons, [=](const Button& button) { return button.spec.action == action; });
    return item == std::end(Buttons) ? 0 : FirstButton + static_cast<UINT>(item - std::begin(Buttons));
}

const wchar_t* ActionHint(UINT id, bool editingPin, bool keepEditing) {
    const auto& button = Buttons[id - FirstButton];
    switch (button.spec.action) {
    case EditorAction::Copy:
        return keepEditing ? L"复制并继续编辑 (Ctrl+C / Enter)" : L"复制并结束截图 (Ctrl+C / Enter)";
    case EditorAction::CopyRecognizedText:
        return L"复制所选文字，未选中时复制全文 (Ctrl+C / Enter)";
    case EditorAction::Pin:
        if (editingPin) return L"应用到贴图 (Ctrl+T)";
        break;
    default: break;
    }
    const auto& hint = ButtonHints()[id - FirstButton];
    return hint.empty() ? button.title : hint.c_str();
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

void FillRoundedColor(HDC dc, const RECT& bounds, unsigned color, int diameter) {
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, GdiColor(color));
    RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, diameter, diameter);
}

HWND MakeControl(HWND parent, const wchar_t* type, const wchar_t* text, DWORD style, RectPx bounds, UINT id) {
    return CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        bounds.left, bounds.top, bounds.Width(), bounds.Height(),
        parent, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
        reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(parent, GWLP_HINSTANCE)), nullptr);
}

}

struct AnnotationToolbar::PaintState {
    HBRUSH editBackground{CreateSolidBrush(GdiColor(Hover))};
    HFONT textFont{};
    HFONT iconFont{};
    HFONT labelFont{};
    unsigned fontDpi{};

    ~PaintState() {
        if (textFont) DeleteObject(textFont);
        if (iconFont) DeleteObject(iconFont);
        if (labelFont) DeleteObject(labelFont);
        if (editBackground) DeleteObject(editBackground);
    }

    void PrepareFonts(unsigned dpi) {
        if (fontDpi == dpi) return;
        if (iconFont) DeleteObject(iconFont);
        if (labelFont) DeleteObject(labelFont);
        iconFont = CreateToolbarIconFont(ToPixels(ToolbarIconDip, dpi));
        labelFont = CreateFontW(-ToPixels(13, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, CaptureFont);
        fontDpi = dpi;
    }
};

struct AnnotationToolbar::AdjustmentRange {
    const wchar_t* label;
    int minimum;
    int maximum;
    int step;
    int value;
};

AnnotationToolbar::AnnotationToolbar(HINSTANCE instance, HWND owner, std::function<void(EditorAction)> action,
                                     ParameterChanged parameterChanged, MenuOwner menuOwner, std::function<void()> moved,
                                     OptionChanged optionChanged)
    : instance_(instance), owner_(owner), action_(std::move(action)), parameterChanged_(std::move(parameterChanged)),
      menuOwner_(std::move(menuOwner)), moved_(std::move(moved)), optionChanged_(std::move(optionChanged)),
      paint_(std::make_unique<PaintState>()) {}

AnnotationToolbar::~AnnotationToolbar() { Close(); }

void AnnotationToolbar::Show(RectPx selection, bool editingPin, bool keepEditing, bool readingText) {
    const RECT bounds{selection.left, selection.top, selection.right, selection.bottom};
    const auto monitor = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
    const auto [work, dpi] = MonitorLayout(monitor);
    const int parameterWidth = ParameterWidth(parameterTool_);
    if (window_ && IsWindowVisible(window_) && selection == selectionScreen_ && monitor == monitor_ &&
        work == workArea_ && dpi == dpi_ && editingPin == editingPin_ && keepEditing == keepEditing_ &&
        readingText == readingText_ && parameterWidth == parameterWidthDip_) {
        if (parametersDirty_) LayoutParameters(layout_.parameters);
        return;
    }
    if (IsParameterDropdown(adjustment_)) CloseAdjustment();
    const std::span<const Button> allButtons{Buttons};
    const auto buttons = readingText ? allButtons.last(RecognitionButtonCount)
                                    : allButtons.first(allButtons.size() - RecognitionButtonCount);
    std::array<ToolbarItemSpec, std::size(Buttons)> specs{};
    size_t count = 0;
    for (const auto& button : buttons) {
        const auto action = button.spec.action;
        if ((!editingPin && action == EditorAction::NewPin) ||
            (editingPin && (action == EditorAction::Scroll || action == EditorAction::Record ||
                            action == EditorAction::RecordWithAudio || action == EditorAction::Reselect))) continue;
        specs[count++] = button.spec;
    }
    auto layout = ArrangeToolbar(work, selection, dpi, std::span{specs}.first(count), parameterWidth, 16);
    layout.window = ApplyToolbarOffset(layout.window, work);
    if (layout.window.Empty()) {
        selectionScreen_ = {};
        if (window_) ShowWindow(window_, SW_HIDE);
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
    readingText_ = readingText;
    parameterWidthDip_ = parameterWidth;
    layout_ = std::move(layout);

    if (!window_) {
        WNDCLASSW windowClass{};
        windowClass.style = CS_DBLCLKS;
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
        for (const auto& button : Buttons) {
            if (std::ranges::find(layout_.direct, button.spec.action, &ToolbarItemPlacement::action) != layout_.direct.end()) continue;
            if (const auto item = GetDlgItem(window_, ButtonId(button.spec.action)); item) {
                if (hovered_ == item) hovered_ = nullptr;
                if (GetWindowLongPtrW(item, GWL_STYLE) & WS_VISIBLE) ShowWindow(item, SW_HIDE);
            }
        }
        for (const auto& item : layout_.direct) {
            const auto id = ButtonId(item.action);
            const auto& info = Buttons[id - FirstButton];
            const auto title = item.action == EditorAction::Pin && editingPin_ ? L"应用" : info.title;
            if (const auto control = PlaceButton(window_, id, title, ActionHint(id, editingPin_, keepEditing_), item.bounds);
                control && (IsWindowEnabled(control) != FALSE) != ActionEnabled(item.action)) {
                EnableWindow(control, ActionEnabled(item.action));
            }
        }
        if (!layout_.more.Empty()) PlaceButton(window_, MoreButton, L"更多操作", L"更多操作", layout_.more);
        else if (const auto more = GetDlgItem(window_, MoreButton); more) ShowWindow(more, SW_HIDE);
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
    if (relayout || parametersDirty_) LayoutParameters(layout_.parameters);
    if (relayout) InvalidateRect(window_, nullptr, FALSE);
}

void AnnotationToolbar::FollowSelection(RectPx selection) {
    if (!window_ || selection.Empty() || selection == selectionScreen_) return;
    if (IsParameterDropdown(adjustment_)) CloseAdjustment();
    const RECT bounds{selection.left, selection.top, selection.right, selection.bottom};
    const auto monitor = MonitorFromRect(&bounds, MONITOR_DEFAULTTONEAREST);
    if (monitor != monitor_ || !IsWindowVisible(window_)) {
        Show(selection, editingPin_, keepEditing_, readingText_);
        return;
    }

    // Keep the client layout, window region and stacking order during a same-monitor move.
    const PointPx size{layout_.window.Width(), layout_.window.Height()};
    const auto position = ApplyToolbarOffset(PlaceToolbar(workArea_, selection, size, dpi_), workArea_);
    const auto current = ScreenBounds();
    if (!current || position.Empty()) return;
    if (*current != position && !SetWindowPos(window_, nullptr, position.left, position.top, 0, 0,
        SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOZORDER | SWP_NOSIZE)) return;
    layout_.window = position;
    selectionScreen_ = selection;
}

/// Preserve a user's toolbar offset while keeping the surface inside the work area.
RectPx AnnotationToolbar::ApplyToolbarOffset(RectPx automatic, RectPx work) const noexcept {
    if (automatic.Empty() || work.Empty()) return automatic;
    const int left = std::clamp(automatic.left + toolbarOffset_.x, work.left, work.right - automatic.Width());
    const int top = std::clamp(automatic.top + toolbarOffset_.y, work.top, work.bottom - automatic.Height());
    return Offset(automatic, left - automatic.left, top - automatic.top);
}

/// Move the toolbar as a group and notify the overlay of its new avoidance bounds.
void AnnotationToolbar::MoveToolbar(RectPx target, bool notify) {
    const auto current = ScreenBounds();
    if (!current || target.Empty() || target == *current) return;
    if (!SetWindowPos(window_, nullptr, target.left, target.top, 0, 0,
        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER)) return;
    layout_.window = target;
    if (notify && moved_) moved_();
}

void AnnotationToolbar::SetParameters(EditorAction tool, AnnotationParameters parameters) {
    if (parameterTool_ == tool && parameters_ == parameters) return;
    if (parameterTool_ != tool && (adjustment_ == SizeButton || IsParameterDropdown(adjustment_))) CloseAdjustment();
    parameterTool_ = tool;
    parameters_ = parameters;
    parametersDirty_ = true;
}

std::optional<AnnotationParameters> AnnotationToolbar::SizeAfterSteps(int steps) const {
    if (!HasParameters(parameterTool_)) return {};
    const auto spec = SizesFor(parameterTool_);
    const int current = DisplaySize(parameterTool_, parameters_);
    const int next = std::clamp(current + steps * spec.step, spec.minimum, spec.maximum);
    if (current == next) return {};
    return WithDisplaySize(parameterTool_, parameters_, next);
}

std::wstring AnnotationToolbar::SizeLabel(AnnotationParameters parameters) const {
    return std::wstring(SizesFor(parameterTool_).label) + L" " +
        PixelValue(DisplaySize(parameterTool_, parameters));
}

void AnnotationToolbar::SetActive(EditorAction action) {
    if (active_ == action) return;
    const auto previous = active_;
    active_ = action;
    if (IsShape(action)) shape_ = action;
    if (!window_) return;
    for (const auto id : {ButtonId(previous), ButtonId(action), MoreButton}) {
        if (!id) continue;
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

std::optional<RectPx> AnnotationToolbar::CaptureOptionsBounds() const noexcept {
    return VisibleBounds(optionsWindow_);
}

void AnnotationToolbar::ShowCaptureOptions(RectPx selection, PointPx size, CaptureAppearance appearance, unsigned aspect,
                                           bool rememberAppearance) {
    if (MenuOpen()) return;
    const auto hide = [&] {
        if (optionsWindow_ && IsWindowVisible(optionsWindow_)) ShowWindow(optionsWindow_, SW_HIDE);
    };
    if (!window_ || selection.Empty()) {
        if (adjustment_ >= FirstCaptureOption) CloseAdjustment();
        hide();
        return;
    }
    const auto px = [this](int dip) { return ToPixels(dip, dpi_); };
    const int padding = px(4);
    const int button = px(28);
    const auto label = std::to_wstring(selection.left) + L", " + std::to_wstring(selection.top) +
        L"   " + std::to_wstring(size.x) + L" × " + std::to_wstring(size.y) + L" px";
    const int controls = static_cast<int>(std::size(CaptureOptions));
    const PointPx extent{std::min(workArea_.Width(), px(24 + 7 * static_cast<int>(label.size())) + controls * button),
                         button + 2 * padding};
    const auto bounds = ArrangeOverlayPanels(workArea_, selection, {INT_MIN, INT_MIN}, extent, {}, ScreenBounds(), dpi_).info;
    if (bounds.Empty() || bounds.Width() < controls * button + 2 * padding) {
        hide();
        return;
    }
    const bool newSize = !optionsWindow_ || bounds.Width() != optionsBounds_.Width() ||
        bounds.Height() != optionsBounds_.Height();
    const bool changed = appearance != appearance_ || aspect != aspect_;
    const bool appearanceButtonsChanged = appearance.border != appearance_.border || rememberAppearance != rememberAppearance_;
    const bool labelChanged = label != optionsLabel_;
    optionsLabel_ = label;
    appearance_ = appearance;
    aspect_ = aspect;
    rememberAppearance_ = rememberAppearance;
    const auto previous = optionsBounds_;
    optionsBounds_ = bounds;
    if (!optionsWindow_) {
        optionsWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, ToolbarClass,
            L"截图外观", WS_POPUP | WS_CLIPCHILDREN, bounds.left, bounds.top, bounds.Width(), bounds.Height(),
            owner_, nullptr, instance_, this);
        if (!optionsWindow_) return;
    }
    if (newSize) {
        const int diameter = px(2 * PanelRadius);
        const auto clip = CreateRoundRectRgn(0, 0, bounds.Width() + 1, bounds.Height() + 1, diameter, diameter);
        if (clip && !SetWindowRgn(optionsWindow_, clip, FALSE)) DeleteObject(clip);
        int x = bounds.Width() - padding - controls * button;
        for (UINT i = 0; i < std::size(CaptureOptions); ++i, x += button) {
            PlaceButton(optionsWindow_, FirstCaptureOption + i, CaptureOptions[i].label, CaptureOptions[i].label,
                {x, padding, x + button, padding + button});
        }
    }
    if (bounds != previous || !IsWindowVisible(optionsWindow_)) {
        SetWindowPos(optionsWindow_, HWND_TOPMOST, bounds.left, bounds.top, bounds.Width(), bounds.Height(),
            SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    }
    if (newSize || labelChanged) InvalidateRect(optionsWindow_, nullptr, FALSE);
    if (changed) {
        for (UINT i = 0; i < std::size(CaptureOptions); ++i) {
            if (const auto control = GetDlgItem(optionsWindow_, FirstCaptureOption + i)) InvalidateRect(control, nullptr, FALSE);
        }
    }
    if (appearanceButtonsChanged && adjustmentWindow_ && adjustment_ >= FirstCaptureOption) {
        RedrawWindow(adjustmentWindow_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
}

void AnnotationToolbar::KeepAbove(std::span<const HWND> overlays) const {
    if (textWindow_ || MenuOpen()) return;
    for (const auto panel : {window_, optionsWindow_, adjustmentWindow_}) {
        if (!panel || !IsWindowVisible(panel)) continue;
        for (auto above = GetWindow(panel, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
            if (std::ranges::find(overlays, above) == overlays.end()) continue;
            SetWindowPos(panel, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            break;
        }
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
    if (adjustmentWindow_ && GetParent(item.hwndItem) == adjustmentWindow_) {
        DrawAdjustmentButton(item);
        return;
    }
    if (item.CtlID >= FirstCaptureOption && item.CtlID < FirstCaptureOption + std::size(CaptureOptions)) {
        DrawCaptureOption(item);
        return;
    }
    if (item.CtlID == SizeButton || item.CtlID == StrokeButton || item.CtlID == ArrowButton ||
        item.CtlID == RectangleChoice || item.CtlID == EllipseChoice ||
        item.CtlID == CustomColorButton || (item.CtlID >= FirstColor && item.CtlID < FirstColor + std::size(Colors))) {
        DrawParameter(item);
        return;
    }
    const bool menu = item.CtlID == MoreButton;
    if (!menu && (item.CtlID < FirstButton || item.CtlID >= FirstButton + std::size(Buttons))) return;
    const Button* info = menu ? nullptr : &Buttons[item.CtlID - FirstButton];
    const bool primary = info && info->spec.action == EditorAction::CopyRecognizedText;
    const bool imageCopy = info && info->spec.action == EditorAction::Copy;
    const auto layoutAction = active_ == EditorAction::Ellipse ? EditorAction::Rectangle : active_;
    const bool shape = info && info->spec.action == EditorAction::Rectangle;
    const bool active = menu ? std::ranges::find(layout_.overflow, layoutAction) != layout_.overflow.end()
                             : info->spec.action == layoutAction;
    const bool enabled = !(item.itemState & ODS_DISABLED);
    const bool pressed = enabled && (item.itemState & ODS_SELECTED);
    const bool hover = enabled && hovered_ == item.hwndItem;
    const unsigned fill = primary ? (pressed ? AccentPressed : hover ? AccentHover : Accent)
        : pressed ? Pressed : active ? Active : hover ? Hover : Panel;
    const unsigned ink = !enabled ? Disabled : primary ? Shade : active || imageCopy ? AccentHover : Text;
    const auto dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    auto& paint = *paint_;
    paint.PrepareFonts(dpi_);
    FillColor(dc, item.rcItem, Panel);
    if (fill != Panel) FillRoundedColor(dc, item.rcItem, fill, ToPixels(12, dpi_));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GdiColor(ink));
    auto iconBounds = item.rcItem;
    const bool showLabel = info && info->spec.compactWidthDip > 0 &&
        iconBounds.right - iconBounds.left >= ToPixels(60, dpi_);
    if (showLabel) iconBounds.right = iconBounds.left + ToPixels(34, dpi_);
    const bool drewIcon = DrawToolbarGlyph(dc, paint.iconFont,
        menu ? ToolbarGlyph::More : shape ? ToolbarGlyph::Shapes : ToolbarIcon(info->spec.action), iconBounds);
    if (showLabel || !drewIcon) {
        SelectObject(dc, paint.labelFont ? paint.labelFont : GetStockObject(DEFAULT_GUI_FONT));
        const wchar_t* title = menu ? L"⋯"
            : editingPin_ && info->spec.action == EditorAction::Pin ? L"应用" : info->title;
        auto labelBounds = item.rcItem;
        if (drewIcon) labelBounds.left = iconBounds.right;
        DrawTextW(dc, title, -1, &labelBounds, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS |
            (drewIcon ? DT_LEFT : DT_CENTER));
    }
    RestoreDC(dc, saved);
}

void AnnotationToolbar::DrawCaptureOption(const DRAWITEMSTRUCT& item) {
    const auto index = item.CtlID - FirstCaptureOption;
    const bool active[]{appearance_.radius > 0, aspect_ != 0, appearance_.shadow != 0, appearance_.border != ImageBorder::None};
    const bool hover = hovered_ == item.hwndItem;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const auto dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    paint_->PrepareFonts(dpi_);
    FillColor(dc, item.rcItem, Panel);
    const bool expanded = item.CtlID == adjustment_;
    if (pressed || hover || active[index] || expanded) {
        RECT highlight = item.rcItem;
        InflateRect(&highlight, -ToPixels(1, dpi_), -ToPixels(1, dpi_));
        FillRoundedColor(dc, highlight, pressed ? Pressed : active[index] || expanded ? Active : Hover, ToPixels(10, dpi_));
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GdiColor(active[index] || expanded ? AccentHover : Text));
    if (!DrawToolbarGlyph(dc, paint_->iconFont, CaptureOptions[index].icon, item.rcItem)) {
        SelectObject(dc, paint_->labelFont ? paint_->labelFont : GetStockObject(DEFAULT_GUI_FONT));
        auto rect = item.rcItem;
        DrawTextW(dc, CaptureOptions[index].label, 1, &rect, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }
    RestoreDC(dc, saved);
}

void AnnotationToolbar::OpenCaptureOption(UINT control) {
    if (MenuOpen() || !CaptureOptionsBounds()) return;
    RECT button{};
    if (!GetWindowRect(GetDlgItem(optionsWindow_, control), &button)) return;
    if (control != AspectOption) {
        OpenAdjustment(control, optionsBounds_, {button.left, button.top, button.right, button.bottom}, true);
        return;
    }
    CloseAdjustment();
    const HWND owner = menuOwner_();
    if (!owner) return;
    const auto tracking = menuOpen_;
    const auto changed = optionChanged_;
    auto items = StyleMenu(1, CaptureAspectNames, aspect_);
    for (size_t i = 0; i < items.size(); ++i) items[i].aspectSample = CaptureAspects[i];
    *tracking = true;
    if (tooltip_) SendMessageW(tooltip_, TTM_POP, 0, 0);
    const auto choice = ShowToolbarMenu(owner, optionsBounds_, button.right, TPM_RIGHTALIGN, dpi_, items, true);
    *tracking = false;
    if (choice) changed(CaptureOption::Aspect, choice - 1, false);
}

/// Display the overflow menu beside its button or at a toolbar right-click.
void AnnotationToolbar::OpenMenu(std::optional<PointPx> anchor) {
    CloseAdjustment();
    const auto bounds = ScreenBounds();
    if (!bounds || textWindow_ || layout_.overflow.empty()) return;
    std::vector<ContextMenuItem> items;
    int previousGroup = -1;
    for (auto action : layout_.overflow) {
        if (action == EditorAction::CancelRecognition && !recognitionPending_) continue;
        const auto id = ButtonId(action);
        const auto& item = Buttons[id - FirstButton];
        if (previousGroup >= 0 && previousGroup != item.spec.group) items.emplace_back();
        previousGroup = item.spec.group;
        if (action == EditorAction::Rectangle) {
            ContextMenuItem shapes{0, L"形状", {}, true, false, ToolbarGlyph::Shapes};
            shapes.children = ShapeMenu(active_);
            items.push_back(std::move(shapes));
            continue;
        }
        const auto title = editingPin_ && action == EditorAction::Pin ? L"应用到贴图"
            : action == EditorAction::Copy ? keepEditing_ ? L"复制并继续编辑" : L"复制并结束截图"
            : item.title;
        items.emplace_back(id, title, item.shortcut ? item.shortcut : L"", ActionEnabled(action), action == active_,
                           ToolbarIcon(action));
    }
    if (HasParameters(parameterTool_) && (layout_.parameters.Empty() || anchor)) {
        ContextMenuItem settings{0, L"工具参数"};
        settings.icon = ToolbarGlyph::Sliders;
        if (parameterTool_ != EditorAction::Mosaic) {
            ContextMenuItem colors{0, L"颜色"};
            for (size_t i = 0; i < std::size(Colors); ++i) {
                const auto& [color, label] = Colors[i];
                auto& choice = colors.children.emplace_back(FirstColor + static_cast<UINT>(i), label,
                                                            L"", true, parameters_.color == color);
                choice.colorSample = RGB(color.red, color.green, color.blue);
            }
            colors.children.emplace_back(CustomColorButton, L"自定义颜色…");
            settings.children.push_back(std::move(colors));
        }
        if (HasStroke(parameterTool_)) {
            ContextMenuItem style{0, L"线型"};
            style.children = StrokeMenu(parameters_.stroke);
            settings.children.push_back(std::move(style));
        }
        if (parameterTool_ == EditorAction::Arrow) {
            ContextMenuItem arrows{0, L"箭头方向"};
            arrows.children = ArrowMenu(parameters_.arrowEnds);
            settings.children.push_back(std::move(arrows));
        }
        if (IsShape(parameterTool_) && std::ranges::find(layout_.overflow, EditorAction::Rectangle) == layout_.overflow.end()) {
            ContextMenuItem shapes{0, L"形状"};
            shapes.children = ShapeMenu(parameterTool_);
            settings.children.push_back(std::move(shapes));
        }
        settings.children.emplace_back(SizeButton, std::wstring(SizesFor(parameterTool_).label) + L"…");
        if (!items.empty()) items.emplace_back();
        items.push_back(std::move(settings));
    }
    const HWND menuOwner = menuOwner_();
    if (!menuOwner || MenuOpen()) return;
    // Keep the callbacks valid if a nested message closes the screenshot.
    const auto tracking = menuOpen_;
    const HWND toolbarWindow = window_;
    const auto action = action_;
    const auto changed = parameterChanged_;
    const auto active = parameterTool_;
    const auto parameters = parameters_;
    *tracking = true;
    if (tooltip_) SendMessageW(tooltip_, TTM_POP, 0, 0);
    const auto id = anchor ? ShowContextMenu(menuOwner, *anchor, items, {TPM_NOANIMATION})
        : ShowToolbarMenu(menuOwner, *bounds, bounds->right, TPM_RIGHTALIGN, dpi_, items);
    *tracking = false;
    if (id == CustomColorButton || id == SizeButton) {
        if (IsWindow(toolbarWindow)) PostMessageW(toolbarWindow, DeferredToolbarMenu, id, 0);
    } else if (id == RectangleChoice || id == EllipseChoice) {
        action(id == RectangleChoice ? EditorAction::Rectangle : EditorAction::Ellipse);
    } else if (const auto value = ChooseParameter(active, parameters, id)) changed(active, *value, false);
    else if (id >= FirstButton && id < FirstButton + std::size(Buttons)) action(Buttons[id - FirstButton].spec.action);
}

/// Arrange only the controls supported by the active tool.
void AnnotationToolbar::LayoutParameters(RectPx band) {
    parametersDirty_ = false;
    mosaicSlider_ = {};
    int offset = 0;
    const auto left = [&] { return band.left + ToPixels(offset, dpi_); };
    const auto place = [&](UINT id, const wchar_t* name, const wchar_t* hint, int widthDip) {
        const int x = left();
        offset += widthDip;
        if (const auto item = PlaceButton(window_, id, name, hint, {x, band.top, left(), band.bottom})) {
            InvalidateRect(item, nullptr, FALSE);
        }
    };
    const auto hide = [&](UINT id) {
        if (const auto item = GetDlgItem(window_, id); item && (GetWindowLongPtrW(item, GWL_STYLE) & WS_VISIBLE)) {
            if (hovered_ == item) hovered_ = nullptr;
            ShowWindow(item, SW_HIDE);
        }
    };
    const auto hideColors = [&] {
        hide(CustomColorButton);
        for (size_t i = 0; i < std::size(Colors); ++i) hide(FirstColor + static_cast<UINT>(i));
    };
    if (band.Empty()) {
        for (const auto id : {ArrowButton, StrokeButton, SizeButton, RectangleChoice, EllipseChoice}) hide(id);
        hideColors();
        return;
    }
    if (parameterTool_ == EditorAction::Arrow) place(ArrowButton, L"箭头方向", L"选择箭头方向", PreviewCellDip);
    else hide(ArrowButton);
    if (HasStroke(parameterTool_)) place(StrokeButton, L"线型", L"实线、虚线或点线", PreviewCellDip);
    else hide(StrokeButton);

    const auto size = PixelValue(DisplaySize(parameterTool_, parameters_));
    place(SizeButton, size.c_str(), L"选择大小 · 选区内滚轮或 [ / ] 调整", SizeCellDip);
    if (IsShape(parameterTool_)) {
        place(RectangleChoice, L"矩形", L"矩形", ShapeCellDip);
        place(EllipseChoice, L"椭圆", L"椭圆", ShapeCellDip);
    } else {
        hide(RectangleChoice);
        hide(EllipseChoice);
    }
    if (parameterTool_ == EditorAction::Mosaic) {
        hideColors();
        mosaicSlider_ = {left(), band.top, band.right, band.bottom};
        const RECT bounds{mosaicSlider_.left, mosaicSlider_.top, mosaicSlider_.right, mosaicSlider_.bottom};
        InvalidateRect(window_, &bounds, FALSE);
    } else {
        place(CustomColorButton, L"自定义颜色", L"选择自定义颜色", ColorCellDip);
        for (size_t i = 0; i < std::size(Colors); ++i) {
            place(FirstColor + static_cast<UINT>(i), Colors[i].label, Colors[i].label, ColorCellDip);
        }
    }
}

/// Draw the current choices, including samples of the chosen stroke and arrow.
void AnnotationToolbar::DrawParameter(const DRAWITEMSTRUCT& item) {
    const auto dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    RECT bounds = item.rcItem;
    const bool hover = hovered_ == item.hwndItem;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool isSize = item.CtlID == SizeButton;
    const bool isPreview = item.CtlID == StrokeButton || item.CtlID == ArrowButton;
    FillColor(dc, bounds, Panel);
    if (item.CtlID == RectangleChoice || item.CtlID == EllipseChoice) {
        const auto shape = item.CtlID == RectangleChoice ? EditorAction::Rectangle : EditorAction::Ellipse;
        const bool selected = parameterTool_ == shape;
        const unsigned fill = selected ? (pressed ? AccentPressed : Accent) : pressed ? Pressed : hover ? Hover : Panel;
        InflateRect(&bounds, -ToPixels(2, dpi_), -ToPixels(1, dpi_));
        if (fill != Panel) FillRoundedColor(dc, bounds, fill, ToPixels(10, dpi_));
        paint_->PrepareFonts(dpi_);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GdiColor(selected ? Shade : Text));
        DrawToolbarGlyph(dc, paint_->iconFont, shape == EditorAction::Ellipse ? ToolbarGlyph::Circle : ToolbarGlyph::Square, bounds);
        RestoreDC(dc, saved);
        return;
    }
    paint_->PrepareFonts(dpi_);
    SetBkMode(dc, TRANSPARENT);
    if (isSize || isPreview) {
        RECT surface = bounds;
        InflateRect(&surface, -ToPixels(2, dpi_), -ToPixels(1, dpi_));
        const unsigned fill = pressed ? Pressed : hover ? Hover : isSize ? Active : Panel;
        if (fill != Panel) FillRoundedColor(dc, surface, fill, ToPixels(10, dpi_));
        SelectObject(dc, paint_->labelFont ? paint_->labelFont : GetStockObject(DEFAULT_GUI_FONT));
        SetTextColor(dc, GdiColor(isSize ? AccentHover : Text));
        auto textRect = bounds;
        textRect.right -= ToPixels(18, dpi_);
        if (item.CtlID == ArrowButton) {
            DrawToolbarGlyph(dc, paint_->iconFont, ArrowIcon(parameters_.arrowEnds), textRect);
        } else if (item.CtlID == StrokeButton) {
            RECT sample{bounds.left + ToPixels(8, dpi_), bounds.top, textRect.right - ToPixels(5, dpi_), bounds.bottom};
            DrawStrokeSample(dc, sample, parameters_.stroke, GdiColor(Text), dpi_);
        } else {
            wchar_t title[48]{};
            GetWindowTextW(item.hwndItem, title, static_cast<int>(std::size(title)));
            DrawTextW(dc, title, -1, &textRect, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_END_ELLIPSIS);
        }
        RECT arrowRect{textRect.right, bounds.top, bounds.right - ToPixels(3, dpi_), bounds.bottom};
        SetTextColor(dc, GdiColor(Muted));
        if (!DrawToolbarGlyph(dc, paint_->iconFont, ToolbarGlyph::ChevronDown, arrowRect)) {
            DrawTextW(dc, L"▾", 1, &arrowRect, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        }
    } else {
        const bool custom = item.CtlID == CustomColorButton;
        const auto color = custom ? parameters_.color : Colors[item.CtlID - FirstColor].color;
        const bool fixedColor = std::ranges::any_of(Colors, [&](const auto& option) { return option.color == color; });
        const bool chosen = custom ? !fixedColor : color == parameters_.color;
        const int edge = std::min(bounds.right - bounds.left, bounds.bottom - bounds.top) - ToPixels(5, dpi_);
        const int left = (bounds.left + bounds.right - edge) / 2;
        const int top = (bounds.top + bounds.bottom - edge) / 2;
        RECT sample{left, top, left + edge, top + edge};
        const unsigned rgb = (static_cast<unsigned>(color.red) << 16) |
                             (static_cast<unsigned>(color.green) << 8) | color.blue;
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCBrushColor(dc, GdiColor(rgb));
        SetDCPenColor(dc, GdiColor(hover || chosen ? Accent : Border));
        const int radius = ToPixels(8, dpi_);
        RoundRect(dc, sample.left, sample.top, sample.right, sample.bottom, radius, radius);
        if (custom || chosen) {
            SetTextColor(dc, GdiColor(color.red + color.green + color.blue > 415 ? Shade : Text));
            if (!DrawToolbarGlyph(dc, paint_->iconFont, custom ? ToolbarGlyph::Pipette : ToolbarGlyph::Check, sample)) {
                DrawTextW(dc, custom ? L"+" : L"✓", 1, &sample, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
            }
        }
    }
    RestoreDC(dc, saved);
}

/// Update the mosaic strength and preview it without adding intermediate history entries.
void AnnotationToolbar::UpdateMosaic(PointPx point, bool preview) {
    if (!window_ || mosaicSlider_.Empty()) return;
    const int padding = ToPixels(9, dpi_);
    const int left = mosaicSlider_.left + padding;
    const int right = mosaicSlider_.right - padding;
    if (left >= right) return;
    const int offset = std::clamp(point.x, left, right) - left;
    parameters_.mosaicBlock = MosaicMinimum + static_cast<unsigned>(
        MulDiv(offset, static_cast<int>(MosaicMaximum - MosaicMinimum), right - left));
    const auto size = PixelValue(static_cast<int>(parameters_.mosaicBlock));
    SetDlgItemTextW(window_, SizeButton, size.c_str());
    const RECT rect{mosaicSlider_.left, mosaicSlider_.top, mosaicSlider_.right, mosaicSlider_.bottom};
    InvalidateRect(window_, &rect, FALSE);
    parameterChanged_(EditorAction::Mosaic, parameters_, preview);
}

/// Open parameter popups on the overlay thread after the activating click has completed.
void AnnotationToolbar::OpenParameterMenu(UINT control) {
    if (MenuOpen() || !HasParameters(parameterTool_)) return;
    if (IsParameterDropdown(control)) {
        OpenParameterDropdown(control);
        return;
    }
    if (control == SizeButton) {
        const auto toolbar = ScreenBounds();
        auto button = GetDlgItem(window_, SizeButton);
        if (!IsWindowVisible(button)) button = GetDlgItem(window_, MoreButton);
        RECT anchor{};
        if (toolbar && GetWindowRect(button, &anchor)) {
            OpenAdjustment(control, *toolbar, {anchor.left, anchor.top, anchor.right, anchor.bottom}, false);
        }
        return;
    }
    CloseAdjustment();
    const HWND owner = menuOwner_();
    if (!owner) return;
    const auto active = parameterTool_;
    const auto parameters = parameters_;
    const auto changed = parameterChanged_;
    const auto tracking = menuOpen_;
    if (control == CustomColorButton) {
        std::array<COLORREF, 16> colors{};
        CHOOSECOLORW picker{sizeof(picker)};
        picker.hwndOwner = owner;
        picker.rgbResult = RGB(parameters.color.red, parameters.color.green, parameters.color.blue);
        picker.lpCustColors = colors.data();
        picker.Flags = CC_RGBINIT | CC_FULLOPEN;
        *tracking = true;
        const bool chosen = ChooseColorW(&picker) != FALSE;
        *tracking = false;
        if (chosen) {
            auto updated = parameters;
            updated.color = {GetBValue(picker.rgbResult), GetGValue(picker.rgbResult), GetRValue(picker.rgbResult), parameters.color.alpha};
            changed(active, updated, false);
        }
        return;
    }
}

void AnnotationToolbar::OpenParameterDropdown(UINT control) {
    const bool toggle = adjustment_ == control && adjustmentWindow_;
    CloseAdjustment();
    if (toggle) {
        if (moved_) moved_();
        return;
    }
    const auto button = GetDlgItem(window_, control);
    const auto toolbar = ScreenBounds();
    auto anchor = VisibleBounds(button);
    if (!toolbar || !anchor || anchor->Empty()) return;

    const bool stroke = control == StrokeButton;
    const auto& names = stroke ? PatternNames : ArrowNames;
    const int rows = static_cast<int>(names.size());
    const int available = workArea_.Height() - (anchor->bottom - toolbar->top);
    const int rowHeight = std::min(ToPixels(31, dpi_), (available - 2) / rows);
    if (rowHeight < 1) return;
    const int height = rowHeight * rows + 2;
    const int shift = std::max(0, anchor->bottom + height - workArea_.bottom);
    if (shift > 0) {
        toolbarBeforeDropdown_ = *toolbar;
        MoveToolbar(Offset(*toolbar, 0, -shift), false);
        anchor = VisibleBounds(button);
        if (!anchor || anchor->bottom + height > workArea_.bottom) {
            MoveToolbar(std::exchange(toolbarBeforeDropdown_, {}), false);
            return;
        }
    }

    const int width = anchor->Width();
    adjustmentWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, ToolbarClass,
        stroke ? L"线型选项" : L"箭头方向选项", WS_POPUP | WS_CLIPCHILDREN,
        anchor->left, anchor->bottom, width, height, owner_, nullptr, instance_, this);
    if (!adjustmentWindow_) {
        MoveToolbar(std::exchange(toolbarBeforeDropdown_, {}), false);
        return;
    }
    const int diameter = ToPixels(10, dpi_);
    const auto clip = CreateRoundRectRgn(0, 0, width, height, diameter, diameter);
    if (clip && !SetWindowRgn(adjustmentWindow_, clip, FALSE)) DeleteObject(clip);
    adjustment_ = control;
    const UINT first = stroke ? FirstPattern : FirstArrow;
    dropdownChoice_ = first + (stroke ? static_cast<UINT>(parameters_.stroke) : static_cast<UINT>(parameters_.arrowEnds));
    for (int i = 0; i < rows; ++i) {
        if (!PlaceButton(adjustmentWindow_, first + static_cast<UINT>(i), names[i], names[i],
                         {1, 1 + i * rowHeight, width - 1, 1 + (i + 1) * rowHeight})) {
            CloseAdjustment();
            return;
        }
    }
    if (tooltip_) SendMessageW(tooltip_, TTM_POP, 0, 0);
    ShowWindow(adjustmentWindow_, SW_SHOWNOACTIVATE);
    if (moved_) moved_();
}

std::optional<RectPx> AnnotationToolbar::AdjustmentBounds() const noexcept {
    return VisibleBounds(adjustmentWindow_);
}

AnnotationToolbar::AdjustmentRange AnnotationToolbar::AdjustmentValues() const {
    switch (adjustment_) {
    case RadiusOption: return {L"半径", 0, MaxCaptureRadius, 1, appearance_.radius};
    case ShadowOption: return {L"大小", 0, MaxCaptureShadow, 1, static_cast<int>(appearance_.shadow)};
    case BorderOption: return {L"宽度", 1, MaxCaptureBorder, 1, static_cast<int>(appearance_.borderWidth)};
    default: {
        const auto size = SizesFor(parameterTool_);
        return {size.label, size.minimum, size.maximum, size.step, DisplaySize(parameterTool_, parameters_)};
    }
    }
}

void AnnotationToolbar::OpenAdjustment(UINT control, RectPx panel, RectPx anchor, bool above) {
    const bool toggle = adjustmentWindow_ && adjustment_ == control;
    CloseAdjustment();
    if (toggle || !menuOwner_()) {
        if (moved_) moved_();
        return;
    }
    const auto px = [this](int dip) { return ToPixels(dip, dpi_); };
    const bool effects = control == ShadowOption || control == BorderOption;
    const int width = std::min(px(294), workArea_.Width());
    const int height = px(effects ? 105 : 46);
    if (width <= 0 || height > workArea_.Height()) return;
    const int gap = px(5);
    const int before = panel.top - gap - height;
    const int after = panel.bottom + gap;
    const int preferred = above ? before : after;
    const int alternate = above ? after : before;
    const int x = std::clamp(anchor.left, workArea_.left, workArea_.right - width);
    const int y = std::clamp(preferred >= workArea_.top && preferred + height <= workArea_.bottom ? preferred : alternate,
        workArea_.top, workArea_.bottom - height);
    adjustmentWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE, ToolbarClass,
        L"调节参数", WS_POPUP | WS_CLIPCHILDREN, x, y, width, height, owner_, nullptr, instance_, this);
    if (!adjustmentWindow_) return;
    const int diameter = px(2 * PanelRadius);
    const auto clip = CreateRoundRectRgn(0, 0, width + 1, height + 1, diameter, diameter);
    if (clip && !SetWindowRgn(adjustmentWindow_, clip, FALSE)) DeleteObject(clip);
    const auto box = [&](int left, int top, int right, int bottom) {
        return RectPx{MulDiv(left, width, 294), px(top), MulDiv(right, width, 294), px(bottom)};
    };
    const auto button = [&](UINT id, const wchar_t* text, RectPx bounds) {
        PlaceButton(adjustmentWindow_, id, text, text, bounds);
    };
    if (effects) {
        button(ShadowTab, L"阴影", box(8, 8, 74, 34));
        button(BorderTab, L"边框", box(78, 8, 144, 34));
        for (UINT i = 0; i < ImageBorderNames.size(); ++i) {
            const int left = 153 + 32 * static_cast<int>(i);
            button(FirstBorderColor + i, ImageBorderNames[i], box(left, 8, left + 29, 34));
        }
        button(RememberAppearance, L"记住截图外观", box(8, 75, 150, 98));
    }
    const int row = effects ? 42 : 8;
    button(AdjustmentDecrease, L"−", box(177, row, 206, row + 30));
    button(AdjustmentIncrease, L"+", box(252, row, 284, row + 30));
    const auto slider = MakeControl(adjustmentWindow_, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS,
        box(59, row, 170, row + 30), AdjustmentSlider);
    if (!slider) {
        CloseAdjustment();
        return;
    }
    SetAdjustment(control);
    if (tooltip_) SendMessageW(tooltip_, TTM_POP, 0, 0);
    ShowWindow(adjustmentWindow_, SW_SHOWNOACTIVATE);
    if (moved_) moved_();
}

void AnnotationToolbar::SetAdjustment(UINT control) {
    if (adjustmentPreview_) ApplyAdjustment(false);
    const auto previous = adjustment_;
    adjustment_ = control;
    const auto range = AdjustmentValues();
    const HWND slider = GetDlgItem(adjustmentWindow_, AdjustmentSlider);
    SetWindowTextW(slider, range.label);
    SendMessageW(slider, TBM_SETRANGEMAX, FALSE, (range.maximum - range.minimum) / range.step);
    SendMessageW(slider, TBM_SETPAGESIZE, 0, 1);
    SendMessageW(slider, TBM_SETPOS, TRUE, (range.value - range.minimum) / range.step);
    for (UINT i = 0; i < ImageBorderNames.size(); ++i) {
        if (const auto color = GetDlgItem(adjustmentWindow_, FirstBorderColor + i)) {
            ShowWindow(color, control == BorderOption ? SW_SHOWNA : SW_HIDE);
        }
    }
    RedrawWindow(adjustmentWindow_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    if (optionsWindow_) {
        for (const auto id : {previous, control}) {
            if (const auto button = GetDlgItem(optionsWindow_, id)) InvalidateRect(button, nullptr, FALSE);
        }
    }
}

void AnnotationToolbar::CloseAdjustment() {
    if (!adjustmentWindow_) return;
    if (adjustmentPreview_) ApplyAdjustment(false);
    DestroyWindow(std::exchange(adjustmentWindow_, nullptr));
    if (optionsWindow_) {
        if (const auto button = GetDlgItem(optionsWindow_, adjustment_)) InvalidateRect(button, nullptr, FALSE);
    }
    adjustment_ = 0;
    dropdownChoice_ = 0;
    if (!toolbarBeforeDropdown_.Empty()) MoveToolbar(std::exchange(toolbarBeforeDropdown_, {}), false);
}

bool AnnotationToolbar::AdjustmentKey(UINT key) {
    if (!adjustmentWindow_) return false;
    if (key == VK_ESCAPE) CloseAdjustment();
    else if (IsParameterDropdown(adjustment_)) {
        const UINT first = adjustment_ == StrokeButton ? FirstPattern : FirstArrow;
        const UINT count = static_cast<UINT>(PatternNames.size());
        if (key == VK_RETURN) AdjustmentCommand(dropdownChoice_);
        else if (key == VK_UP || key == VK_DOWN) {
            dropdownChoice_ = first + (dropdownChoice_ - first + (key == VK_UP ? count - 1 : 1)) % count;
            hovered_ = nullptr;
            RedrawWindow(adjustmentWindow_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        } else return false;
    } else if (key == VK_LEFT || key == VK_DOWN) AdjustmentCommand(AdjustmentDecrease);
    else if (key == VK_RIGHT || key == VK_UP) AdjustmentCommand(AdjustmentIncrease);
    else return false;
    return true;
}

void AnnotationToolbar::AdjustmentCommand(UINT command) {
    if (IsParameterDropdown(adjustment_)) {
        const auto active = parameterTool_;
        const auto selected = ChooseParameter(active, parameters_, command);
        CloseAdjustment();
        if (selected) parameterChanged_(active, *selected, false);
        return;
    }
    if (command == ShadowTab || command == BorderTab) {
        SetAdjustment(command == ShadowTab ? ShadowOption : BorderOption);
    } else if (command == RememberAppearance) {
        optionChanged_(CaptureOption::Remember, !rememberAppearance_, false);
    } else if (command >= FirstBorderColor && command < FirstBorderColor + ImageBorderNames.size()) {
        optionChanged_(CaptureOption::Border, command - FirstBorderColor, false);
    } else if (command == AdjustmentDecrease || command == AdjustmentIncrease) {
        const auto slider = GetDlgItem(adjustmentWindow_, AdjustmentSlider);
        const auto pos = SendMessageW(slider, TBM_GETPOS, 0, 0);
        SendMessageW(slider, TBM_SETPOS, TRUE, pos + (command == AdjustmentDecrease ? -1 : 1));
        if (pos != SendMessageW(slider, TBM_GETPOS, 0, 0)) ApplyAdjustment(false);
    }
}

void AnnotationToolbar::ApplyAdjustment(bool preview) {
    adjustmentPreview_ = preview;
    const auto range = AdjustmentValues();
    const auto pos = SendDlgItemMessageW(adjustmentWindow_, AdjustmentSlider, TBM_GETPOS, 0, 0);
    const int value = range.minimum + static_cast<int>(pos) * range.step;
    RECT number{};
    GetClientRect(adjustmentWindow_, &number);
    const int width = number.right;
    const int row = adjustment_ == ShadowOption || adjustment_ == BorderOption ? 42 : 8;
    number = {MulDiv(209, width, 294), ToPixels(row, dpi_), MulDiv(251, width, 294), ToPixels(row + 30, dpi_)};
    InvalidateRect(adjustmentWindow_, &number, FALSE);
    if (adjustment_ == SizeButton) {
        const auto updated = WithDisplaySize(parameterTool_, parameters_, value);
        const auto size = PixelValue(value);
        SetDlgItemTextW(window_, SizeButton, size.c_str());
        if (const auto button = GetDlgItem(window_, SizeButton)) InvalidateRect(button, nullptr, FALSE);
        parameterChanged_(parameterTool_, updated, preview);
    } else {
        const auto option = adjustment_ == RadiusOption ? CaptureOption::Radius
            : adjustment_ == ShadowOption ? CaptureOption::Shadow : CaptureOption::BorderWidth;
        optionChanged_(option, static_cast<unsigned>(value), preview);
    }
}

void AnnotationToolbar::DrawAdjustmentButton(const DRAWITEMSTRUCT& item) {
    if (IsParameterDropdown(adjustment_)) {
        DrawParameterChoice(item);
        return;
    }
    const auto dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    const auto id = item.CtlID;
    auto rect = item.rcItem;
    const bool color = id >= FirstBorderColor && id < FirstBorderColor + ImageBorderNames.size();
    const auto index = color ? id - FirstBorderColor : 0;
    const bool selected = (id == ShadowTab && adjustment_ == ShadowOption) ||
        (id == BorderTab && adjustment_ == BorderOption) || (color && index == static_cast<unsigned>(appearance_.border));
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool hover = hovered_ == item.hwndItem;
    FillColor(dc, rect, Panel);
    FillRoundedColor(dc, rect, pressed ? Pressed : selected ? Active : hover ? Hover : Field, ToPixels(9, dpi_));
    paint_->PrepareFonts(dpi_);
    SelectObject(dc, paint_->labelFont ? paint_->labelFont : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GdiColor(selected ? AccentHover : Text));
    if (color && index != 0) {
        InflateRect(&rect, -ToPixels(5, dpi_), -ToPixels(5, dpi_));
        FillRoundedColor(dc, rect, ImageBorderColors[index], ToPixels(5, dpi_));
        if (selected) {
            SetTextColor(dc, GdiColor(index == static_cast<unsigned>(ImageBorder::Dark) ? Text : Shade));
            DrawToolbarGlyph(dc, paint_->iconFont, ToolbarGlyph::Check, rect);
        }
    } else {
        wchar_t title[48]{};
        GetWindowTextW(item.hwndItem, title, static_cast<int>(std::size(title)));
        const auto label = id == RememberAppearance ? (rememberAppearance_ ? L"☑  记住截图外观" : L"☐  记住截图外观")
            : color ? L"无" : title;
        DrawTextW(dc, label, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
    RestoreDC(dc, saved);
}

void AnnotationToolbar::DrawParameterChoice(const DRAWITEMSTRUCT& item) {
    const HDC dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    const bool stroke = adjustment_ == StrokeButton;
    const UINT first = stroke ? FirstPattern : FirstArrow;
    const UINT index = item.CtlID - first;
    const bool checked = index == (stroke ? static_cast<UINT>(parameters_.stroke) : static_cast<UINT>(parameters_.arrowEnds));
    const bool highlighted = hovered_ == item.hwndItem || (!hovered_ && dropdownChoice_ == item.CtlID);
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const auto bounds = item.rcItem;
    FillColor(dc, bounds, Panel);
    if (pressed || checked || highlighted) {
        auto highlight = bounds;
        InflateRect(&highlight, -1, -1);
        FillRoundedColor(dc, highlight, pressed ? Pressed : checked ? Active : Hover, ToPixels(8, dpi_));
    }
    paint_->PrepareFonts(dpi_);
    SetBkMode(dc, TRANSPARENT);
    const int inset = ToPixels(10, dpi_);
    const RECT sample{bounds.left + inset, bounds.top, bounds.right - inset, bounds.bottom};
    if (stroke) {
        DrawStrokeSample(dc, sample, static_cast<StrokePattern>(index), GdiColor(AccentHover), dpi_);
    } else {
        SetTextColor(dc, GdiColor(checked ? AccentHover : Text));
        DrawToolbarGlyph(dc, paint_->iconFont, ArrowIcon(static_cast<ArrowEnds>(index)), sample);
    }
    RestoreDC(dc, saved);
}

void AnnotationToolbar::DrawAdjustmentLabels(HDC dc, RECT rect) {
    const auto px = [this](int dip) { return ToPixels(dip, dpi_); };
    const auto x = [width = rect.right](int dip) { return MulDiv(dip, width, 294); };
    const bool effects = adjustment_ == ShadowOption || adjustment_ == BorderOption;
    const int row = effects ? 42 : 8;
    const auto range = AdjustmentValues();
    const auto pos = SendDlgItemMessageW(adjustmentWindow_, AdjustmentSlider, TBM_GETPOS, 0, 0);
    const auto number = PixelValue(range.minimum + static_cast<int>(pos) * range.step);
    RECT label{x(11), px(row), x(57), px(row + 30)};
    RECT value{x(209), px(row), x(251), px(row + 30)};
    paint_->PrepareFonts(dpi_);
    const auto font = SelectObject(dc, paint_->labelFont ? paint_->labelFont : GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GdiColor(Text));
    DrawTextW(dc, range.label, -1, &label, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    SetTextColor(dc, GdiColor(AccentHover));
    DrawTextW(dc, number.c_str(), -1, &value, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (effects) FillColor(dc, {px(8), px(37), rect.right - px(8), px(37) + 1}, Border);
    SelectObject(dc, font);
}

LRESULT AnnotationToolbar::DrawAdjustmentSlider(const NMCUSTOMDRAW& draw) {
    if (draw.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    const auto dc = draw.hdc;
    const int saved = SaveDC(dc);
    if (!saved) return CDRF_DODEFAULT;
    RECT bounds{}, channel{}, thumb{};
    GetClientRect(draw.hdr.hwndFrom, &bounds);
    SendMessageW(draw.hdr.hwndFrom, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
    SendMessageW(draw.hdr.hwndFrom, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
    const int x = (thumb.left + thumb.right) / 2;
    const int y = (bounds.top + bounds.bottom) / 2;
    const int bar = std::max(1, ToPixels(2, dpi_));
    const int thumbWidth = ToPixels(5, dpi_);
    const int thumbHeight = ToPixels(8, dpi_);
    FillColor(dc, bounds, Panel);
    FillRoundedColor(dc, {channel.left, y - bar, channel.right, y + bar}, Border, 2 * bar);
    FillRoundedColor(dc, {channel.left, y - bar, x, y + bar}, Accent, 2 * bar);
    FillRoundedColor(dc, {x - thumbWidth, y - thumbHeight, x + thumbWidth, y + thumbHeight}, AccentHover, ToPixels(5, dpi_));
    RestoreDC(dc, saved);
    return CDRF_SKIPDEFAULT;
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
    if (window == adjustmentWindow_ && !IsParameterDropdown(adjustment_)) DrawAdjustmentLabels(dc, rect);
    if (window == optionsWindow_) {
        const int edge = rect.right - ToPixels(4, dpi_) - static_cast<int>(std::size(CaptureOptions)) * ToPixels(28, dpi_);
        const int inset = ToPixels(9, dpi_);
        FillColor(dc, {edge - 2, inset, edge - 1, rect.bottom - inset}, Border);
        paint_->PrepareFonts(dpi_);
        const auto font = SelectObject(dc, paint_->labelFont ? paint_->labelFont : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, GdiColor(Text));
        RECT label{inset, 0, edge - inset, rect.bottom};
        DrawTextW(dc, optionsLabel_.c_str(), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, font);
    }
    if (window == window_) {
        if (!layout_.grip.Empty()) {
            paint_->PrepareFonts(dpi_);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, GdiColor(AccentHover));
            const RECT grip{layout_.grip.left, layout_.grip.top, layout_.grip.right, layout_.grip.bottom};
            FillRoundedColor(dc, grip, Active, ToPixels(10, dpi_));
            DrawToolbarGlyph(dc, paint_->iconFont, ToolbarGlyph::Grip, grip);
        }
        const int inset = ToPixels(12, dpi_);
        const int mainBottom = layout_.parameters.Empty() ? static_cast<int>(rect.bottom)
            : layout_.parameters.top - ToPixels(ParameterRowGap, dpi_);
        for (int divider : layout_.dividers) {
            FillColor(dc, {divider, inset, divider + 1, mainBottom - inset}, Border);
        }
        if (!layout_.parameters.Empty()) {
            const int y = layout_.parameters.top - ToPixels(ParameterRowGap, dpi_) / 2;
            FillColor(dc, {inset, y, rect.right - inset, y + 1}, Border);
        }
    }
    if (window == window_ && !mosaicSlider_.Empty()) {
        const int padding = ToPixels(9, dpi_);
        const int left = mosaicSlider_.left + padding;
        const int right = mosaicSlider_.right - padding;
        const int middle = (mosaicSlider_.top + mosaicSlider_.bottom) / 2;
        const int value = static_cast<int>(std::clamp(parameters_.mosaicBlock, MosaicMinimum, MosaicMaximum) - MosaicMinimum);
        const int knob = left + MulDiv(value, right - left, MosaicMaximum - MosaicMinimum);
        FillColor(dc, {left, middle - 1, right, middle + 2}, Border);
        FillColor(dc, {left, middle - 1, knob, middle + 2}, Accent);
        const int radius = ToPixels(5, dpi_);
        FillRoundedColor(dc, {knob - radius, middle - radius, knob + radius, middle + radius}, Text, 2 * radius);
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
    draggingMosaic_ = draggingToolbar_ = false;
    adjustmentPreview_ = false;
    CloseAdjustment();
    if (textWindow_) DestroyWindow(textWindow_);
    if (tooltip_) DestroyWindow(tooltip_);
    if (optionsWindow_) DestroyWindow(optionsWindow_);
    if (window_) DestroyWindow(window_);
    tooltip_ = nullptr;
    mosaicSlider_ = {};
    toolbarOffset_ = {};
    hovered_ = nullptr;
    window_ = nullptr;
    optionsWindow_ = nullptr;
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
    case WM_NOTIFY:
        if (window == self->adjustmentWindow_ && lParam) {
            const auto hdr = reinterpret_cast<const NMHDR*>(lParam);
            if (hdr->idFrom == AdjustmentSlider && hdr->code == NM_CUSTOMDRAW) {
                return self->DrawAdjustmentSlider(*reinterpret_cast<const NMCUSTOMDRAW*>(lParam));
            }
        }
        break;
    case WM_HSCROLL:
        if (window == self->adjustmentWindow_ && reinterpret_cast<HWND>(lParam) == GetDlgItem(window, AdjustmentSlider)) {
            const auto event = LOWORD(wParam);
            if (event != TB_ENDTRACK || self->adjustmentPreview_) self->ApplyAdjustment(event == TB_THUMBTRACK);
            return 0;
        }
        break;
    case WM_CONTEXTMENU:
        if (window == self->adjustmentWindow_) return 0;
        self->menuAnchor_ = ContextMenuPoint(window, lParam);
        PostMessageW(self->window_, DeferredToolbarMenu, MoreButton, 0);
        return 0;
    case DeferredToolbarMenu:
        if (!self->MenuOpen()) {
            if (wParam == MoreButton) self->OpenMenu(std::exchange(self->menuAnchor_, std::nullopt));
            else if (wParam >= FirstCaptureOption && wParam < FirstCaptureOption + std::size(CaptureOptions)) {
                self->OpenCaptureOption(static_cast<UINT>(wParam));
            }
            else self->OpenParameterMenu(static_cast<UINT>(wParam));
        }
        return 0;
    case WM_SETCURSOR: {
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(window, &point);
        if (window == self->window_ && (self->draggingToolbar_ || self->layout_.grip.Contains({point.x, point.y}))) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            return TRUE;
        }
        break;
    }
    case WM_LBUTTONDBLCLK:
        if (window == self->window_ && self->layout_.grip.Contains({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)})) {
            self->toolbarOffset_ = {};
            const auto rect = self->layout_.window;
            self->MoveToolbar(PlaceToolbar(self->workArea_, self->selectionScreen_, {rect.Width(), rect.Height()}, self->dpi_));
            return 0;
        }
        [[fallthrough]];
    case WM_LBUTTONDOWN: {
        if (window != self->adjustmentWindow_) self->CloseAdjustment();
        const PointPx point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (window == self->window_ && self->layout_.grip.Contains(point)) {
            POINT screen{point.x, point.y};
            ClientToScreen(window, &screen);
            self->dragStartPointer_ = {screen.x, screen.y};
            self->dragStartWindow_ = self->layout_.window;
            self->draggingToolbar_ = true;
            SetCapture(window);
            return 0;
        }
        if (window == self->window_ && self->mosaicSlider_.Contains(point)) {
            self->mosaicStart_ = self->parameters_.mosaicBlock;
            self->draggingMosaic_ = true;
            SetCapture(window);
            self->UpdateMosaic(point, true);
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE:
        if (self->draggingToolbar_ && window == self->window_) {
            POINT screen{};
            GetCursorPos(&screen);
            const auto start = self->dragStartWindow_;
            const auto work = self->workArea_;
            const int x = std::clamp(start.left + static_cast<int>(screen.x) - self->dragStartPointer_.x, work.left, work.right - start.Width());
            const int y = std::clamp(start.top + static_cast<int>(screen.y) - self->dragStartPointer_.y, work.top, work.bottom - start.Height());
            const auto automatic = PlaceToolbar(work, self->selectionScreen_, {start.Width(), start.Height()}, self->dpi_);
            if (!automatic.Empty()) {
                self->toolbarOffset_ = {x - automatic.left, y - automatic.top};
                self->MoveToolbar(Offset(start, x - start.left, y - start.top));
            }
            return 0;
        }
        if (self->draggingMosaic_ && window == self->window_) {
            self->UpdateMosaic({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}, true);
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (self->draggingToolbar_ && window == self->window_) {
            self->draggingToolbar_ = false;
            ReleaseCapture();
            return 0;
        }
        if (self->draggingMosaic_ && window == self->window_) {
            self->draggingMosaic_ = false;
            ReleaseCapture();
            self->UpdateMosaic({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}, false);
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        if (window == self->window_) self->draggingToolbar_ = false;
        if (window == self->window_ && self->draggingMosaic_) {
            self->draggingMosaic_ = false;
            self->parameters_.mosaicBlock = self->mosaicStart_;
            self->parametersDirty_ = true;
            self->parameterChanged_(EditorAction::Mosaic, self->parameters_, false);
        }
        break;
    case WM_COMMAND: {
        const UINT id = LOWORD(wParam);
        if (HIWORD(wParam) != BN_CLICKED || !lParam) break;
        if (window == self->adjustmentWindow_) {
            self->AdjustmentCommand(id);
            return 0;
        }
        if (window == self->optionsWindow_) {
            PostMessageW(self->window_, DeferredToolbarMenu, id, 0);
            return 0;
        }
        if (id == MoreButton || id == SizeButton || id == StrokeButton || id == ArrowButton || id == CustomColorButton) {
            self->menuAnchor_.reset();
            PostMessageW(self->window_, DeferredToolbarMenu, id, 0);
        }
        else if (id == RectangleChoice || id == EllipseChoice) {
            self->CloseAdjustment();
            self->action_(id == RectangleChoice ? EditorAction::Rectangle : EditorAction::Ellipse);
        } else if (id >= FirstColor && id < FirstColor + std::size(Colors)) {
            self->CloseAdjustment();
            if (const auto value = ChooseParameter(self->parameterTool_, self->parameters_, id)) {
                self->parameterChanged_(self->parameterTool_, *value, false);
            }
        } else if (id >= FirstButton && id < FirstButton + std::size(Buttons)) {
            self->CloseAdjustment();
            const auto action = Buttons[id - FirstButton].spec.action;
            self->action_(action == EditorAction::Rectangle ? self->shape_ : action);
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
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, CaptureFont);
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
