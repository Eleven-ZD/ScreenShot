#include "ui/SettingsWindow.h"
#include "ui/ContextMenu.h"
#include "ui/CaptureUiStyle.h"

#include <commctrl.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <winrt/base.h>

#include <algorithm>
#include <array>

namespace screenshot {
namespace {

constexpr wchar_t WindowClass[] = L"ScreenshotTool.Settings";
enum : UINT {
    GeneralPage = 100, CapturePage, SavePage, RecordingPage, HintsPage, SaveCommand, ResetCommand, Status,
    HotkeyLabel, HotkeyField, HotkeyHint, PinBorderLabel, PinBorderValue, FolderLabel, FolderField, BrowseCommand, OpenFolderCommand,
    ModeLabel, ModeValue, SnapLabel, SnapValue, ZoomLabel, ZoomValue, BorderLabel, BorderValue, FormatLabel, FormatValue,
    KeepLabel, KeepValue, OcrCopyLabel, OcrCopyValue, AfterLabel, AfterValue, AfterHint, DelayLabel, DelayValue,
    AudioLabel, AudioValue, FpsLabel, FpsValue, AudioHint, HintsLabel, HintsValue,
    SectionHeading
};

constexpr std::array<const wchar_t*, 5> PageNames{L"常规", L"截图", L"保存", L"录屏", L"提示"};

/// Map fields to their settings pages independently of the control creation order.
UINT FieldPage(UINT id) noexcept {
    if (id <= PinBorderValue) return GeneralPage;
    if (id <= OpenFolderCommand || (id >= FormatLabel && id <= OcrCopyValue)) return SavePage;
    if (id <= DelayValue) return CapturePage;
    return id <= AudioHint ? RecordingPage : HintsPage;
}

/// Convert a palette entry into a Windows color.
constexpr COLORREF SettingsColor(unsigned color) noexcept {
    return RGB((color >> 16) & 255, (color >> 8) & 255, color & 255);
}
constexpr std::array<const wchar_t*, 3> Modes{L"矩形选区", L"自由选区", L"多窗口选区"};
constexpr std::array<const wchar_t*, 3> Borders{L"细 · 2 px", L"标准 · 3 px", L"粗 · 4 px"};
constexpr std::array<const wchar_t*, 2> Formats{L"PNG", L"JPEG"};
constexpr std::array<const wchar_t*, 4> Audio{L"静音", L"系统声音", L"麦克风", L"系统声音和麦克风"};
constexpr std::array AfterNames{L"进入标注", L"显示操作菜单", L"复制到剪贴板", L"快速保存到目录", L"贴图到屏幕"};
constexpr std::array AfterHints{
    L"确认选区后打开标注工具。", L"每次截图后选择复制、保存、贴图或识别文字。",
    L"复制后是否继续编辑，由「保存」页的选项决定。", L"使用「保存」页的目录、格式和继续编辑选项。",
    L"确认截图后立即打开置顶贴图。"
};
static_assert(AfterNames.size() == AfterHints.size() && AfterNames.size() == static_cast<size_t>(AfterCaptureMode::Pin) + 1);
constexpr std::array<const wchar_t*, 4> Delays{L"立即", L"3 秒", L"5 秒", L"10 秒"};
constexpr std::array<const wchar_t*, 2> Flags{L"关闭", L"开启"};
constexpr std::array ChoiceButtons{ModeValue, SnapValue, ZoomValue, BorderValue, FormatValue,
                                   KeepValue, OcrCopyValue, AfterValue, DelayValue, AudioValue, FpsValue, HintsValue, PinBorderValue};

std::wstring ControlText(HWND control) {
    const int length = GetWindowTextLengthW(control);
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    text.resize(static_cast<size_t>(GetWindowTextW(control, text.data(), length + 1)));
    return text;
}

UINT FromControlModifiers(BYTE flags) noexcept {
    return ((flags & HOTKEYF_CONTROL) ? MOD_CONTROL : 0u) |
           ((flags & HOTKEYF_ALT) ? MOD_ALT : 0u) |
           ((flags & HOTKEYF_SHIFT) ? MOD_SHIFT : 0u);
}


BYTE ToControlModifiers(UINT flags) noexcept {
    return static_cast<BYTE>(((flags & MOD_CONTROL) ? HOTKEYF_CONTROL : 0) |
                             ((flags & MOD_ALT) ? HOTKEYF_ALT : 0) |
                             ((flags & MOD_SHIFT) ? HOTKEYF_SHIFT : 0));
}

}

/// Format the shortcut that was successfully registered.
std::wstring ShortcutLabel(Hotkey hotkey) {
    std::wstring text;
    if (hotkey.modifiers & MOD_CONTROL) text += L"Ctrl+";
    if (hotkey.modifiers & MOD_ALT) text += L"Alt+";
    if (hotkey.modifiers & MOD_SHIFT) text += L"Shift+";
    if (hotkey.modifiers & MOD_WIN) text += L"Win+";
    const UINT scan = MapVirtualKeyW(hotkey.virtualKey, MAPVK_VK_TO_VSC_EX);
    const LONG key = static_cast<LONG>(((scan & 0xffu) << 16) | ((scan & 0xff00u) ? 0x01000000u : 0u));
    wchar_t name[48]{};
    if (scan && GetKeyNameTextW(key, name, static_cast<int>(std::size(name))) > 0) text += name;
    else if (hotkey.virtualKey >= '0' && hotkey.virtualKey <= 'Z') text += static_cast<wchar_t>(hotkey.virtualKey);
    else return {};
    return text;
}

SettingsWindow::SettingsWindow(HINSTANCE instance, HWND owner, Save save)
    : instance_(instance), owner_(owner), save_(std::move(save)) {}

SettingsWindow::~SettingsWindow() {
    if (window_) DestroyWindow(window_);
}

bool SettingsWindow::CapturingHotkey() const noexcept {
    return window_ && GetFocus() == GetDlgItem(window_, HotkeyField);
}

void SettingsWindow::SyncRecognitionCopy(bool enabled) {
    if (!window_) return;
    original_.copyRecognizedTextDirectly = enabled;
    draft_.copyRecognizedTextDirectly = enabled;
    Refresh();
}

void SettingsWindow::SyncCaptureAppearance(std::optional<CaptureAppearance> appearance) {
    if (!window_) return;
    original_.captureAppearance = appearance;
    draft_.captureAppearance = appearance;
    Refresh();
}

void SettingsWindow::Show(const Settings& settings, bool hotkeyRegistered) {
    if (window_) {
        ShowWindow(window_, SW_RESTORE);
        SetForegroundWindow(window_);
        return;
    }
    original_ = settings;
    draft_ = settings;
    hotkeyRegistered_ = hotkeyRegistered;
    if (!page_) page_ = GeneralPage;
    WNDCLASSW cls{};
    cls.lpfnWndProc = Proc;
    cls.hInstance = instance_;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = WindowClass;
    RegisterClassW(&cls);
    constexpr DWORD flags = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    constexpr DWORD exFlags = WS_EX_TOOLWINDOW;
    const auto bounds = AppWindowBounds({690, 408}, flags, exFlags);
    window_ = CreateWindowExW(exFlags, WindowClass, L"截图工具设置", flags,
        bounds.left, bounds.top, bounds.Width(), bounds.Height(), owner_, nullptr, instance_, this);
    if (!window_) return;
    ShowWindow(window_, SW_SHOW);
    SetForegroundWindow(window_);
    SetFocus(GetDlgItem(window_, page_));
}

/// Create all fields once so switching pages preserves the draft and text controls.
void SettingsWindow::CreateControls() {
    for (UINT i = 0; i < PageNames.size(); ++i) style_.Button(PageNames[i], GeneralPage + i);
    const auto label = [this](UINT id, const wchar_t* text) {
        style_.Control(L"STATIC", text, SS_LEFT | SS_ENDELLIPSIS, id);
    };
    label(SectionHeading, L"");
    label(HotkeyLabel, L"区域截图快捷键");
    const auto hotkey = style_.Control(HOTKEY_CLASSW, L"", WS_TABSTOP, HotkeyField);
    SetWindowSubclass(hotkey, HotkeyProc, 1, reinterpret_cast<DWORD_PTR>(this));
    label(HotkeyHint, L"聚焦输入框后按下组合键。");
    label(PinBorderLabel, L"贴图边框样式");
    style_.Button(L"", PinBorderValue);
    label(FolderLabel, L"快速保存目录");
    const auto edit = style_.Control(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, FolderField);
    InstallEditContextMenu(edit);
    style_.Button(L"浏览…", BrowseCommand);
    style_.Button(L"打开目录", OpenFolderCommand);
    label(ModeLabel, L"默认区域选区");
    style_.Button(L"", ModeValue);
    label(SnapLabel, L"自动吸附窗口与控件");
    style_.Button(L"", SnapValue);
    label(ZoomLabel, L"像素放大镜");
    style_.Button(L"", ZoomValue);
    label(BorderLabel, L"选区边框");
    style_.Button(L"", BorderValue);
    label(FormatLabel, L"快速保存格式");
    style_.Button(L"", FormatValue);
    label(KeepLabel, L"复制或保存后继续编辑");
    style_.Button(L"", KeepValue);
    label(OcrCopyLabel, L"识别文字后直接复制");
    style_.Button(L"", OcrCopyValue);
    label(AfterLabel, L"截图后动作");
    style_.Button(L"", AfterValue);
    label(AfterHint, L"");
    label(DelayLabel, L"截图延时");
    style_.Button(L"", DelayValue);
    label(AudioLabel, L"录屏首选音源");
    style_.Button(L"", AudioValue);
    label(FpsLabel, L"默认录屏帧率");
    style_.Button(L"", FpsValue);
    label(AudioHint, L"音源和帧率也可在开始录屏前另选。");
    label(HintsLabel, L"显示操作提示");
    style_.Button(L"", HintsValue);
    label(Status, L"");
    style_.Button(L"恢复默认值", ResetCommand);
    style_.Button(L"取消", IDCANCEL);
    style_.Button(L"保存", SaveCommand);
    WriteFields();
    Layout();
    ShowPage(page_);
}

/// Lay out the settings navigation, content and persistent footer.
void SettingsWindow::Layout() {
    RECT rect{};
    GetClientRect(window_, &rect);
    const auto px = [&](int dip) { return style_.Px(dip); };
    const int width = rect.right;
    const int height = rect.bottom;
    const int margin = px(14);
    const int footer = height - px(46);
    const int right = width - margin;
    const bool compact = width < px(510);
    navigation_ = compact ? RectPx{0, 0, width, px(52)} : RectPx{0, 0, px(154), footer - px(26)};
    content_ = {compact ? margin : navigation_.right + margin,
                compact ? navigation_.bottom + margin : margin, right, footer - px(28)};
    const auto move = [&](UINT id, int x, int y, int w, int h) {
        if (const auto control = GetDlgItem(window_, id)) {
            MoveWindow(control, x, y, std::max(1, w), std::max(1, h), TRUE);
        }
    };
    constexpr int pageCount = static_cast<int>(PageNames.size());
    const int gap = px(5);
    const int navWidth = compact ? (width - 2 * margin - (pageCount - 1) * gap) / pageCount
                                 : navigation_.Width() - 2 * margin;
    for (int i = 0; i < pageCount; ++i) {
        const int x = margin + (compact ? i * (navWidth + gap) : 0);
        const int y = px(10) + (compact ? 0 : i * (px(32) + gap));
        move(GeneralPage + i, x, y, navWidth, px(32));
    }
    const int left = content_.left + px(16);
    const int insideRight = content_.right - px(16);
    const int insideWidth = std::max(1, insideRight - left);
    const int top = content_.top + px(50);
    const int rowSpace = content_.bottom - top - px(10);
    const int afterHintHeight = page_ == CapturePage && rowSpace >= px(180) ? px(24) : 0;
    const int rowCount = page_ == CapturePage || page_ == SavePage ? 6 : 5;
    const int row = std::clamp((rowSpace - afterHintHeight) / rowCount, px(18), px(38));
    const int valueWidth = std::min(px(198), insideWidth * 46 / 100);
    const auto option = [&](UINT label, UINT button, int y) {
        move(label, left, y + px(4), insideWidth - valueWidth - px(8), row - px(4));
        move(button, insideRight - valueWidth, y, valueWidth, row - px(4));
    };

    move(SectionHeading, left, content_.top + px(10), insideWidth, px(24));
    move(HotkeyLabel, left, top, insideWidth, px(21));
    move(HotkeyField, left, top + px(25), std::min(insideWidth, px(260)), px(32));
    move(HotkeyHint, left, top + px(65), insideWidth, px(24));
    option(PinBorderLabel, PinBorderValue, top + px(104));
    option(ModeLabel, ModeValue, top);
    option(SnapLabel, SnapValue, top + row);
    option(ZoomLabel, ZoomValue, top + 2 * row);
    option(BorderLabel, BorderValue, top + 3 * row);
    option(AfterLabel, AfterValue, top + 4 * row);
    move(AfterHint, left, top + 5 * row, insideWidth, afterHintHeight);
    ShowWindow(GetDlgItem(window_, AfterHint), afterHintHeight ? SW_SHOWNA : SW_HIDE);
    option(DelayLabel, DelayValue, top + 5 * row + afterHintHeight);

    move(FolderLabel, left, top, insideWidth, std::min(px(20), row));
    move(FolderField, left, top + row + px(2), insideWidth - px(85), std::min(px(26), row - px(2)));
    move(BrowseCommand, insideRight - px(76), top + row, px(76), std::min(px(31), row));
    move(OpenFolderCommand, left, top + 2 * row, px(106), std::min(px(29), row));
    option(FormatLabel, FormatValue, top + 3 * row);
    option(KeepLabel, KeepValue, top + 4 * row);
    option(OcrCopyLabel, OcrCopyValue, top + 5 * row);

    option(AudioLabel, AudioValue, top);
    option(FpsLabel, FpsValue, top + row);
    move(AudioHint, left, top + 2 * row + px(7), insideWidth, px(24));
    option(HintsLabel, HintsValue, top);

    move(Status, margin, footer - px(24), right - margin, px(22));
    move(ResetCommand, margin, footer, px(113), px(32));
    move(IDCANCEL, right - px(172), footer, px(78), px(32));
    move(SaveCommand, right - px(84), footer, px(84), px(32));
    InvalidateRect(window_, nullptr, TRUE);
}

/// Separate the navigation, content and footer on the window surface.
void SettingsWindow::PaintSurface() {
    PAINTSTRUCT paint{};
    const auto dc = BeginPaint(window_, &paint);
    if (!style_.HighContrast()) {
        const auto saved = SaveDC(dc);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, SettingsColor(capture_ui::Shade));
        const RECT rail{navigation_.left, navigation_.top, navigation_.right, navigation_.bottom};
        FillRect(dc, &rail, brush);
        SetDCBrushColor(dc, SettingsColor(capture_ui::Border));
        if (!content_.Empty()) {
            const int inset = style_.Px(16);
            const int headerRule = content_.top + style_.Px(39);
            const int footerRule = content_.bottom + style_.Px(2);
            const RECT header{content_.left + inset, headerRule, content_.right - inset, headerRule + 1};
            const RECT footer{style_.Px(14), footerRule, content_.right, footerRule + 1};
            FillRect(dc, &header, brush);
            FillRect(dc, &footer, brush);
        }
        if (saved) RestoreDC(dc, saved);
    }
    EndPaint(window_, &paint);
}

void SettingsWindow::ShowPage(UINT page) {
    const auto previous = page_;
    page_ = page;
    for (UINT id = HotkeyLabel; id <= HintsValue; ++id) {
        if (id == AfterHint) continue;
        ShowWindow(GetDlgItem(window_, id), page_ == FieldPage(id) ? SW_SHOWNA : SW_HIDE);
    }
    SetDlgItemTextW(window_, SectionHeading, PageNames[page_ - GeneralPage]);
    if (page_ != previous) Layout();
    for (const auto id : {previous, page_}) {
        if (const auto button = GetDlgItem(window_, id)) InvalidateRect(button, nullptr, FALSE);
    }
    Refresh();
}

/// Read only fields managed by Windows at the point of validation.
void SettingsWindow::ReadFields() {
    if (!GetDlgItem(window_, SaveCommand)) return;
    const auto shortcut = static_cast<WORD>(SendDlgItemMessageW(window_, HotkeyField, HKM_GETHOTKEY, 0, 0));
    draft_.captureHotkey = {FromControlModifiers(HIBYTE(shortcut)), LOBYTE(shortcut)};
    draft_.saveDirectory = std::filesystem::path(ControlText(GetDlgItem(window_, FolderField)));
}

void SettingsWindow::WriteFields() {
    const auto draft = draft_;
    SendDlgItemMessageW(window_, HotkeyField, HKM_SETHOTKEY,
        MAKEWORD(draft.captureHotkey.virtualKey, ToControlModifiers(draft.captureHotkey.modifiers)), 0);
    SetDlgItemTextW(window_, FolderField, draft.saveDirectory.c_str());
    draft_ = draft;
    Refresh();
}

void SettingsWindow::Refresh() {
    if (!GetDlgItem(window_, SaveCommand)) return;
    SetDlgItemTextW(window_, ModeValue, Modes[static_cast<size_t>(draft_.selectionMode)]);
    SetDlgItemTextW(window_, SnapValue, Flags[draft_.snapToWindows]);
    SetDlgItemTextW(window_, ZoomValue, Flags[draft_.showMagnifier]);
    SetDlgItemTextW(window_, BorderValue, Borders[static_cast<size_t>(draft_.selectionBorder)]);
    SetDlgItemTextW(window_, PinBorderValue, ImageBorderNames[static_cast<size_t>(draft_.pinBorder)]);
    SetDlgItemTextW(window_, FormatValue, Formats[static_cast<size_t>(draft_.quickSaveFormat)]);
    SetDlgItemTextW(window_, KeepValue, Flags[draft_.keepEditingAfterOutput]);
    SetDlgItemTextW(window_, OcrCopyValue, Flags[draft_.copyRecognizedTextDirectly]);
    SetDlgItemTextW(window_, AfterValue, AfterNames[static_cast<size_t>(draft_.afterCapture)]);
    SetDlgItemTextW(window_, AfterHint, AfterHints[static_cast<size_t>(draft_.afterCapture)]);
    SetDlgItemTextW(window_, DelayValue, Delays[static_cast<size_t>(draft_.captureDelay)]);
    SetDlgItemTextW(window_, AudioValue, Audio[static_cast<size_t>(draft_.recordingAudio)]);
    SetDlgItemTextW(window_, FpsValue, (std::to_wstring(draft_.recordingFps) + L" FPS").c_str());
    SetDlgItemTextW(window_, HintsValue, Flags[draft_.showHints]);
    const bool validKey = draft_.captureHotkey.modifiers && draft_.captureHotkey.virtualKey;
    const bool validPath = draft_.saveDirectory.is_absolute();
    const bool changed = draft_ != original_;
    EnableWindow(GetDlgItem(window_, SaveCommand), validKey && validPath && (changed || !hotkeyRegistered_));
    EnableWindow(GetDlgItem(window_, OpenFolderCommand), validPath);
    SetDlgItemTextW(window_, Status, !validKey ? L"请在常规页输入带修饰键的截图快捷键。"
        : !validPath ? L"请在保存页填写绝对路径。" : changed ? L"有未保存的修改。"
        : !hotkeyRegistered_ ? L"截图快捷键未注册，可以更改后保存。" : L"");
}

/// Open a native choices menu and show which value the draft currently uses.
void SettingsWindow::Choose(UINT command) {
    std::span<const wchar_t* const> choices;
    size_t current{};
    std::vector<ContextMenuItem> items;
    switch (command) {
    case ModeValue: choices = Modes; current = static_cast<size_t>(draft_.selectionMode); break;
    case FormatValue: choices = Formats; current = static_cast<size_t>(draft_.quickSaveFormat); break;
    case AfterValue: choices = AfterNames; current = static_cast<size_t>(draft_.afterCapture); break;
    case DelayValue: choices = Delays; current = static_cast<size_t>(draft_.captureDelay); break;
    case AudioValue: choices = Audio; current = static_cast<size_t>(draft_.recordingAudio); break;
    case FpsValue:
        for (const auto fps : RecordingFrameRates) {
            items.emplace_back(fps, std::to_wstring(fps) + L" FPS", L"", true, fps == draft_.recordingFps);
        }
        break;
    case SnapValue: choices = Flags; current = draft_.snapToWindows; break;
    case ZoomValue: choices = Flags; current = draft_.showMagnifier; break;
    case BorderValue: choices = Borders; current = static_cast<size_t>(draft_.selectionBorder); break;
    case PinBorderValue: choices = ImageBorderNames; current = static_cast<size_t>(draft_.pinBorder); break;
    case KeepValue: choices = Flags; current = draft_.keepEditingAfterOutput; break;
    case OcrCopyValue: choices = Flags; current = draft_.copyRecognizedTextDirectly; break;
    case HintsValue: choices = Flags; current = draft_.showHints; break;
    default: return;
    }
    for (size_t i = 0; i < choices.size(); ++i) {
        items.emplace_back(static_cast<UINT>(i + 1), choices[i], L"", true, i == current);
    }
    RECT box{};
    const auto window = window_;
    if (!GetWindowRect(GetDlgItem(window, command), &box)) return;
    const auto choice = ShowContextMenu(window, {box.left, box.bottom}, items,
        {TPM_LEFTALIGN | TPM_VERTICAL, RectPx{box.left, box.top, box.right, box.bottom}});
    if (!choice || window != window_) return;
    const auto value = choice - 1;
    switch (command) {
    case ModeValue: draft_.selectionMode = static_cast<SelectionMode>(value); break;
    case FormatValue: draft_.quickSaveFormat = static_cast<QuickSaveFormat>(value); break;
    case AfterValue: draft_.afterCapture = static_cast<AfterCaptureMode>(value); break;
    case DelayValue: draft_.captureDelay = static_cast<CaptureDelay>(value); break;
    case AudioValue: draft_.recordingAudio = static_cast<RecordingAudio>(value); break;
    case FpsValue: draft_.recordingFps = choice; break;
    case SnapValue: draft_.snapToWindows = value != 0; break;
    case ZoomValue: draft_.showMagnifier = value != 0; break;
    case BorderValue: draft_.selectionBorder = static_cast<SelectionBorder>(value); break;
    case PinBorderValue: draft_.pinBorder = static_cast<ImageBorder>(value); break;
    case KeepValue: draft_.keepEditingAfterOutput = value != 0; break;
    case OcrCopyValue: draft_.copyRecognizedTextDirectly = value != 0; break;
    case HintsValue: draft_.showHints = value != 0; break;
    }
    Refresh();
}

void SettingsWindow::Browse() {
    winrt::com_ptr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.put())))) {
        SetDlgItemTextW(window_, Status, L"无法打开目录选择窗口。");
        return;
    }
    dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    winrt::com_ptr<IShellItem> folder;
    if (SUCCEEDED(SHCreateItemFromParsingName(draft_.saveDirectory.c_str(), nullptr, IID_PPV_ARGS(folder.put())))) {
        dialog->SetFolder(folder.get());
    }
    const auto window = window_;
    winrt::com_ptr<IShellItem> result;
    PWSTR path{};
    if (SUCCEEDED(dialog->Show(window)) && window_ == window && SUCCEEDED(dialog->GetResult(result.put())) &&
        SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(path, CoTaskMemFree);
        SetDlgItemTextW(window_, FolderField, name.get());
        ReadFields();
        Refresh();
    }
}

void SettingsWindow::SaveDraft() {
    if (!IsWindowEnabled(GetDlgItem(window_, SaveCommand))) return;
    ReadFields();
    const auto result = save_(draft_);
    if (result == SettingsSaveResult::Saved) DestroyWindow(window_);
    else SetDlgItemTextW(window_, Status, result == SettingsSaveResult::HotkeyUnavailable
        ? L"无法注册此快捷键，请换一组。" : L"无法写入设置，请检查配置目录权限。");
}

void SettingsWindow::CloseDraft() {
    ReadFields();
    if (draft_ == original_ ||
        MessageBoxW(window_, L"放弃未保存的修改？", L"设置", MB_YESNO | MB_DEFBUTTON2) == IDYES) {
        if (window_) DestroyWindow(window_);
    }
}

/// Paint the native hotkey field while forwarding input to the common control.
LRESULT CALLBACK SettingsWindow::HotkeyProc(HWND field, UINT message, WPARAM wParam, LPARAM lParam,
                                           UINT_PTR id, DWORD_PTR ref) {
    auto& self = *reinterpret_cast<SettingsWindow*>(ref);
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(field, HotkeyProc, id);
        return DefSubclassProc(field, message, wParam, lParam);
    }
    if (message == WM_GETDLGCODE && lParam) {
        const auto& key = *reinterpret_cast<const MSG*>(lParam);
        const bool modified = (GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000);
        if (!modified && (key.wParam == VK_TAB || key.wParam == VK_RETURN)) return 0;
        if (key.message == WM_KEYDOWN || key.message == WM_SYSKEYDOWN) return DLGC_WANTALLKEYS;
    }
    if (!self.style_.HighContrast()) {
        if (message == WM_ERASEBKGND) return TRUE;
        if (message == WM_PAINT) {
            const auto key = static_cast<WORD>(SendMessageW(field, HKM_GETHOTKEY, 0, 0));
            const auto label = ShortcutLabel({FromControlModifiers(HIBYTE(key)), LOBYTE(key)});
            PAINTSTRUCT paint{};
            const auto dc = BeginPaint(field, &paint);
            self.style_.DrawHotkey(field, dc, label.empty() ? L"按下快捷键组合" : label.c_str());
            EndPaint(field, &paint);
            return 0;
        }
    }
    const auto result = DefSubclassProc(field, message, wParam, lParam);
    switch (message) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
    case WM_SETFOCUS: case WM_KILLFOCUS: case HKM_SETHOTKEY:
        InvalidateRect(field, nullptr, TRUE);
        break;
    }
    return result;
}

LRESULT CALLBACK SettingsWindow::Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        const auto self = static_cast<SettingsWindow*>(create->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    const auto self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    if (message == WM_DRAWITEM && wParam >= GeneralPage && wParam <= HintsPage && lParam) {
        self->style_.DrawNavigationButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam), wParam == self->page_);
        return TRUE;
    }
    if (message == WM_DRAWITEM && lParam && std::ranges::find(ChoiceButtons, wParam) != ChoiceButtons.end()) {
        self->style_.DrawChoiceButton(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    }
    if (message == WM_CTLCOLORSTATIC && !self->style_.HighContrast() &&
        GetDlgCtrlID(reinterpret_cast<HWND>(lParam)) == SectionHeading) {
        const auto dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, SettingsColor(capture_ui::Text));
        SetBkColor(dc, SettingsColor(capture_ui::Panel));
        SetDCBrushColor(dc, SettingsColor(capture_ui::Panel));
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    }
    if (const auto styled = self->style_.Handle(message, wParam, lParam)) return *styled;
    switch (message) {
    case WM_CREATE: self->style_.Attach(window, SaveCommand); self->CreateControls(); return 0;
    case WM_SIZE: self->Layout(); return 0;
    case WM_PAINT: self->PaintSurface(); return 0;
    case WM_DPICHANGED:
        self->style_.ApplyDpi(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        self->Layout();
        return 0;
    case WM_COMMAND: {
        const UINT command = LOWORD(wParam);
        if ((command == HotkeyField || command == FolderField) && HIWORD(wParam) == EN_CHANGE) {
            self->ReadFields();
            self->Refresh();
        } else if (command >= GeneralPage && command <= HintsPage) {
            self->ShowPage(command);
        } else if (command == BrowseCommand) self->Browse();
        else if (command == OpenFolderCommand) {
            const auto path = self->draft_.saveDirectory;
            if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
                SetDlgItemTextW(window, Status, L"无法打开保存目录。快存时会尝试创建尚不存在的目录。");
            }
        } else if (command == ResetCommand) {
            self->draft_ = DefaultSettings();
            self->WriteFields();
        } else if (command == SaveCommand || command == IDOK) self->SaveDraft();
        else if (command == IDCANCEL) self->CloseDraft();
        else if (std::ranges::find(ChoiceButtons, command) != ChoiceButtons.end()) self->Choose(command);
        return 0;
    }
    case WM_CLOSE: self->CloseDraft(); return 0;
    case WM_NCDESTROY: self->window_ = nullptr; break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
