#include "ui/RecognitionWindow.h"
#include "io/ClipboardImage.h"
#include "ui/ContextMenu.h"
#include "ui/ToolbarIcons.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <string_view>

namespace screenshot {
namespace {

constexpr wchar_t ClassName[] = L"ScreenshotTool.Recognition";
constexpr UINT ResultText = 201;
constexpr UINT ResultStatus = 202;
constexpr UINT FormatResult = 203;
constexpr UINT CopyAllButton = 204;
constexpr UINT CopyPreference = 205;
constexpr unsigned WindowColor = 0x191C21;
constexpr unsigned ReadingColor = 0x23272E;
constexpr unsigned ReadingText = 0xE9EDF4;
constexpr unsigned SecondaryText = 0xABB5C4;
constexpr unsigned QuietBorder = 0x697484;
constexpr unsigned ScrollThumb = 0x6C788A;
constexpr unsigned AccentText = 0x9CBDFB;

COLORREF Rgb(unsigned color) {
    return RGB((color >> 16) & 255, (color >> 8) & 255, color & 255);
}

RECT NativeRect(RectPx bounds) {
    return {bounds.left, bounds.top, bounds.right, bounds.bottom};
}

void Fill(HDC dc, const RECT& rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void RoundedFill(HDC dc, const RECT& rect, COLORREF color, int diameter) {
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, color);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
}

/// Convert line breaks for display in a multiline Win32 EDIT.
std::wstring EditText(std::wstring_view source) {
    std::wstring display;
    display.reserve(source.size());
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == L'\n' && (i == 0 || source[i - 1] != L'\r')) display += L'\r';
        display += source[i];
    }
    return display;
}

bool EastAsian(wchar_t character) noexcept {
    return (character >= 0x2e80 && character <= 0x9fff) ||
           (character >= 0xac00 && character <= 0xd7af) ||
           (character >= 0xf900 && character <= 0xfaff) || (character >= 0xff00 && character <= 0xffef);
}

bool ListItem(std::wstring_view line) noexcept {
    if (line.starts_with(L"- ") || line.starts_with(L"•")) return true;
    const auto digits = line.find_first_not_of(L"0123456789");
    return digits != std::wstring_view::npos && digits > 0 && digits <= 3 &&
        (line[digits] == L'、' || line[digits] == L')' ||
         (line[digits] == L'.' && (digits + 1 == line.size() || line[digits + 1] < L'0' || line[digits + 1] > L'9')));
}

std::wstring MergeWrappedLines(std::wstring_view source) {
    std::wstring text;
    text.reserve(source.size());
    bool paragraph = false;
    while (!source.empty()) {
        const auto newline = source.find(L'\n');
        auto line = source.substr(0, newline);
        source.remove_prefix(newline == std::wstring_view::npos ? source.size() : newline + 1);
        const auto begin = line.find_first_not_of(L" \t\r");
        if (begin == std::wstring_view::npos) {
            paragraph = !text.empty();
            continue;
        }
        line = line.substr(begin, line.find_last_not_of(L" \t\r") - begin + 1);
        if (!text.empty()) {
            if (paragraph) text += L"\r\n\r\n";
            else if (ListItem(line)) text += L"\r\n";
            else if (!EastAsian(text.back()) || !EastAsian(line.front())) text += L' ';
        }
        text.append(line);
        paragraph = false;
    }
    return text;
}

}

RecognitionWindow::~RecognitionWindow() {
    if (window_) DestroyWindow(window_);
    if (copyIconFont_) DeleteObject(copyIconFont_);
}

void RecognitionWindow::Show(const RecognitionResult& result, bool copyDirectly, std::function<void()> closed) {
    if (!window_) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Proc;
        cls.hInstance = instance_;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = ClassName;
        RegisterClassW(&cls);
        constexpr DWORD flags = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
        constexpr DWORD exFlags = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        const auto bounds = AppWindowBounds({560, 358}, flags, exFlags);
        window_ = CreateWindowExW(exFlags, ClassName, L"识别结果", flags,
            bounds.left, bounds.top, bounds.Width(), bounds.Height(), owner_, nullptr, instance_, this);
    }
    if (!window_) return;
    closed_ = std::move(closed);
    textResult_ = result.kind == RecognitionKind::Text;
    copyDirectly_ = copyDirectly;
    merged_ = false;
    originalText_ = EditText(result.text);
    auto lines = std::wstring_view(originalText_);
    const auto last = lines.find_last_not_of(L"\r\n");
    if (last != std::wstring_view::npos) lines = lines.substr(0, last + 1);
    mergedText_ = textResult_ && lines.find(L'\n') != std::wstring_view::npos
        ? MergeWrappedLines(lines) : std::wstring{};
    SetWindowTextW(window_, textResult_ ? L"识别文本" : L"二维码结果");
    SetWindowTextW(text_, originalText_.c_str());
    const bool available = !originalText_.empty();
    ShowWindow(text_, available ? SW_SHOWNA : SW_HIDE);
    wheelRemainder_ = 0;
    ShowWindow(GetDlgItem(window_, FormatResult), !mergedText_.empty() && mergedText_ != originalText_ ? SW_SHOWNA : SW_HIDE);
    ShowWindow(GetDlgItem(window_, CopyPreference), textResult_ ? SW_SHOWNA : SW_HIDE);
    SetDlgItemTextW(window_, FormatResult, L"排版");
    SendDlgItemMessageW(window_, CopyPreference, BM_SETCHECK, copyDirectly_ ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(GetDlgItem(window_, CopyAllButton), available);
    SetDlgItemTextW(window_, ResultStatus, available ? L""
        : textResult_ ? L"未识别到可复制的文字。" : L"未识别到二维码内容。");
    Layout(window_);
    ShowWindow(window_, IsIconic(window_) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window_);
    if (available) SetFocus(text_);
}

/// Let the text area expand while keeping actions at the window edge.
void RecognitionWindow::Layout(HWND window) {
    RECT client{};
    GetClientRect(window, &client);
    const auto px = [&](int dip) { return style_.Px(dip); };
    const int margin = px(16);
    const int footerHeight = px(32);
    const int right = std::max(margin + 1, static_cast<int>(client.right) - margin);
    const int footer = std::max(margin, static_cast<int>(client.bottom) - margin - footerHeight);
    const int copyWidth = px(78);
    const int formatWidth = mergedText_.empty() || mergedText_ == originalText_ ? 0 : px(74);
    const int copyLeft = right - copyWidth;
    const int formatLeft = formatWidth ? copyLeft - px(8) - formatWidth : copyLeft;
    const int preferenceWidth = textResult_ ? std::min(px(132), std::max(px(86), formatLeft - margin - px(8))) : 0;
    const int statusLeft = margin + (preferenceWidth ? preferenceWidth + px(8) : 0);
    const int statusWidth = formatLeft - px(8) - statusLeft;
    const bool available = !originalText_.empty();
    const bool separateStatus = available && statusWidth < px(108) && GetWindowTextLengthW(GetDlgItem(window, ResultStatus));
    body_ = {margin, px(12), right, std::max(px(13), footer - px(separateStatus ? 37 : 14))};
    scrollTrack_ = {body_.right - px(17), body_.top + px(12), body_.right - px(4), body_.bottom - px(12)};
    const RectPx viewport{body_.left + px(13), body_.top + px(10), scrollTrack_.left - px(3), body_.bottom - px(10)};
    const auto move = [&](UINT id, int x, int y, int w, int h) {
        if (const auto control = GetDlgItem(window, id)) {
            SetWindowPos(control, nullptr, x, y, std::max(1, w), std::max(1, h),
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        }
    };
    if (text_) {
        RECT current{};
        GetWindowRect(text_, &current);
        MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&current), 2);
        const auto desired = NativeRect(viewport);
        if (!EqualRect(&current, &desired)) {
            move(ResultText, viewport.left, viewport.top, viewport.Width(), viewport.Height());
        }
        RECT textBounds{};
        GetClientRect(text_, &textBounds);
        textHeight_ = textBounds.bottom;
        RECT format{};
        SendMessageW(text_, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&format));
        if (!EqualRect(&textBounds, &format)) SendMessageW(text_, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&textBounds));
        if (const auto dc = GetDC(text_)) {
            const auto font = reinterpret_cast<HFONT>(SendMessageW(text_, WM_GETFONT, 0, 0));
            const auto previous = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
            TEXTMETRICW metrics{};
            if (GetTextMetricsW(dc, &metrics)) lineHeight_ = metrics.tmHeight;
            SelectObject(dc, previous);
            ReleaseDC(text_, dc);
        }
    }
    const int statusHeight = px(20);
    if (!available) move(ResultStatus, viewport.left, viewport.top + px(4), viewport.Width(), statusHeight);
    else if (separateStatus) move(ResultStatus, margin, body_.bottom + px(7), right - margin, statusHeight);
    else move(ResultStatus, statusLeft, footer + (footerHeight - statusHeight) / 2, statusWidth, statusHeight);
    move(CopyPreference, margin, footer, preferenceWidth, footerHeight);
    move(FormatResult, formatLeft, footer, formatWidth, footerHeight);
    move(CopyAllButton, copyLeft, footer, copyWidth, footerHeight);
    // Repaint exposed background and child controls after their final positions are set.
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

std::optional<RecognitionWindow::ScrollState> RecognitionWindow::ReadScroll() const {
    if (originalText_.empty() || !text_ || lineHeight_ <= 0 || scrollTrack_.Height() <= 1) return {};
    const int pageLines = std::max(1, textHeight_ / lineHeight_);
    const int lineCount = static_cast<int>(SendMessageW(text_, EM_GETLINECOUNT, 0, 0));
    const int lastStartLine = lineCount - pageLines;
    if (lastStartLine <= 0) return {};

    const int firstLine = static_cast<int>(SendMessageW(text_, EM_GETFIRSTVISIBLELINE, 0, 0));
    const int trackHeight = scrollTrack_.Height();
    const int height = std::clamp(MulDiv(trackHeight, pageLines, lineCount),
                                  std::min(style_.Px(24), trackHeight - 1), trackHeight - 1);
    const int top = scrollTrack_.top + MulDiv(std::clamp(firstLine, 0, lastStartLine), trackHeight - height, lastStartLine);
    const int left = scrollTrack_.left + (scrollTrack_.Width() - style_.Px(4)) / 2;
    return ScrollState{firstLine, lastStartLine, pageLines, {left, top, left + style_.Px(4), top + height}};
}

void RecognitionWindow::InvalidateScroll() const {
    const auto rect = NativeRect(scrollTrack_);
    if (window_) InvalidateRect(window_, &rect, FALSE);
}

void RecognitionWindow::ScrollTo(const ScrollState& scroll, int line) const {
    const int delta = std::clamp(line, 0, scroll.lastStartLine) - scroll.firstLine;
    if (delta) SendMessageW(text_, EM_LINESCROLL, 0, delta);
    InvalidateScroll();
}

void RecognitionWindow::ScrollWheel(int delta) {
    if (const auto scroll = ReadScroll()) {
        wheelRemainder_ += delta;
        const int steps = wheelRemainder_ / WHEEL_DELTA;
        wheelRemainder_ %= WHEEL_DELTA;
        if (!steps) return;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        const int distance = lines == WHEEL_PAGESCROLL ? scroll->pageLines
            : static_cast<int>(std::min(lines, static_cast<UINT>(scroll->pageLines)));
        ScrollTo(*scroll, scroll->firstLine - steps * distance);
    }
}

void RecognitionWindow::DragScroll(int y) {
    if (!scrollGrab_) return;
    if (const auto scroll = ReadScroll()) {
        const int travel = scrollTrack_.Height() - scroll->thumb.Height();
        const int offset = std::clamp(y - scrollTrack_.top - *scrollGrab_, 0, travel);
        ScrollTo(*scroll, MulDiv(offset, scroll->lastStartLine, travel));
    }
}

void RecognitionWindow::DrawSurface(HWND window) const {
    PAINTSTRUCT paint{};
    const auto dc = BeginPaint(window, &paint);
    const bool highContrast = style_.HighContrast();
    Fill(dc, paint.rcPaint, highContrast ? GetSysColor(COLOR_WINDOW) : Rgb(WindowColor));
    if (!body_.Empty()) {
        RoundedFill(dc, NativeRect(body_), highContrast ? GetSysColor(COLOR_WINDOW) : Rgb(ReadingColor), style_.Px(16));
    }
    if (const auto scroll = ReadScroll()) {
        const auto color = highContrast ? GetSysColor(COLOR_HIGHLIGHT) : Rgb(scrollGrab_ ? AccentText : ScrollThumb);
        RoundedFill(dc, NativeRect(scroll->thumb), color, style_.Px(4));
    }
    EndPaint(window, &paint);
}

void RecognitionWindow::DrawAction(const DRAWITEMSTRUCT& item) {
    const auto dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved) return;
    const bool primary = item.CtlID == CopyAllButton;
    const bool enabled = !(item.itemState & ODS_DISABLED);
    const bool focused = enabled && (item.itemState & ODS_FOCUS);
    const bool pressed = enabled && (item.itemState & ODS_SELECTED);
    POINT pointer{};
    GetCursorPos(&pointer);
    const bool hover = enabled && WindowFromPoint(pointer) == item.hwndItem;
    Fill(dc, item.rcItem, Rgb(WindowColor));
    if (primary) {
        const auto fill = !enabled ? ReadingColor : pressed ? 0x2855A8u : hover || focused ? 0x3D75D5u : 0x336ACCu;
        RoundedFill(dc, item.rcItem, Rgb(fill), style_.Px(12));
    } else if (focused || hover || pressed || merged_) {
        RoundedFill(dc, item.rcItem, Rgb(pressed ? 0x343C4Bu : ReadingColor), style_.Px(12));
    }

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, Rgb(!enabled ? QuietBorder : primary ? 0xFFFFFFu : AccentText));
    auto label = item.rcItem;
    bool drewIcon = false;
    if (primary) {
        const int size = style_.Px(17);
        if (copyIconSize_ != size) {
            if (copyIconFont_) DeleteObject(copyIconFont_);
            copyIconFont_ = CreateToolbarIconFont(size);
            copyIconSize_ = size;
        }
        RECT icon = item.rcItem;
        icon.left += style_.Px(15);
        icon.right = icon.left + size;
        drewIcon = DrawToolbarGlyph(dc, copyIconFont_, ToolbarGlyph::Copy, icon);
        if (drewIcon) label.left = icon.right + style_.Px(5);
    }
    const auto font = reinterpret_cast<HFONT>(SendMessageW(item.hwndItem, WM_GETFONT, 0, 0));
    SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    wchar_t title[24]{};
    GetWindowTextW(item.hwndItem, title, static_cast<int>(std::size(title)));
    DrawTextW(dc, title, -1, &label, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | (drewIcon ? DT_LEFT : DT_CENTER));
    RestoreDC(dc, saved);
}

void RecognitionWindow::DrawPreference(HWND control, HDC dc) const {
    RECT rect{};
    GetClientRect(control, &rect);
    Fill(dc, rect, Rgb(WindowColor));
    const int saved = SaveDC(dc);
    if (!saved) return;
    const bool checked = SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool focused = GetFocus() == control;
    const int size = style_.Px(14);
    const int top = (rect.bottom - size) / 2;
    RECT mark{1, top, size + 1, top + size};
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, Rgb(checked ? AccentText : WindowColor));
    SetDCPenColor(dc, Rgb(checked || focused ? AccentText : QuietBorder));
    RoundRect(dc, mark.left, mark.top, mark.right, mark.bottom, style_.Px(4), style_.Px(4));
    SetBkMode(dc, TRANSPARENT);
    const auto font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
    SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
    if (checked) {
        SetTextColor(dc, Rgb(WindowColor));
        DrawTextW(dc, L"✓", 1, &mark, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    }
    SetTextColor(dc, Rgb(focused ? AccentText : SecondaryText));
    rect.left = mark.right + style_.Px(8);
    wchar_t label[40]{};
    GetWindowTextW(control, label, static_cast<int>(std::size(label)));
    DrawTextW(dc, label, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    RestoreDC(dc, saved);
}

void RecognitionWindow::SetStatus(const wchar_t* text) {
    const bool wasVisible = GetWindowTextLengthW(GetDlgItem(window_, ResultStatus)) != 0;
    SetDlgItemTextW(window_, ResultStatus, text);
    if (wasVisible != (*text != L'\0')) Layout(window_);
}

/// Copy the result itself and give feedback without interrupting selection.
void RecognitionWindow::CopyAll() {
    if (originalText_.empty()) return;
    const auto result = TryWriteClipboardText(window_, merged_ ? mergedText_ : originalText_);
    SetStatus(SUCCEEDED(result) ? L"已复制" : L"剪贴板正在使用，可以重试");
}

void RecognitionWindow::ToggleFormat() {
    if (mergedText_.empty() || mergedText_ == originalText_) return;
    merged_ = !merged_;
    SetWindowTextW(text_, (merged_ ? mergedText_ : originalText_).c_str());
    SetDlgItemTextW(window_, FormatResult, merged_ ? L"恢复原文" : L"排版");
    SetStatus(L"");
}

void RecognitionWindow::ToggleCopyPreference() {
    if (!textResult_ || !setCopyPreference_) return;
    const bool checked = SendDlgItemMessageW(window_, CopyPreference, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (!setCopyPreference_(checked)) {
        SendDlgItemMessageW(window_, CopyPreference, BM_SETCHECK, copyDirectly_ ? BST_CHECKED : BST_UNCHECKED, 0);
        SetStatus(L"无法保存自动复制设置");
        return;
    }
    copyDirectly_ = checked;
    SetStatus(L"");
}

/// Handle result shortcuts from the text field and footer controls.
LRESULT CALLBACK RecognitionWindow::ResultShortcutProc(HWND control, UINT message, WPARAM wParam, LPARAM lParam,
                                                        UINT_PTR id, DWORD_PTR data) {
    const auto self = reinterpret_cast<RecognitionWindow*>(data);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(control, ResultShortcutProc, id);
    const bool edit = control == self->text_;
    const bool preference = GetDlgCtrlID(control) == CopyPreference;
    if (preference && !self->style_.HighContrast()) {
        if (message == WM_ERASEBKGND) return TRUE;
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            const auto dc = BeginPaint(control, &paint);
            self->DrawPreference(control, dc);
            EndPaint(control, &paint);
            return 0;
        }
        if (message == WM_PRINTCLIENT) {
            self->DrawPreference(control, reinterpret_cast<HDC>(wParam));
            return 0;
        }
    }
    if (edit && message == WM_MOUSEWHEEL) {
        self->ScrollWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    if (message == WM_KEYDOWN && wParam == VK_ESCAPE) {
        PostMessageW(GetParent(control), WM_CLOSE, 0, 0);
        return 0;
    }

    if (edit) {
        if (message == WM_KEYDOWN && wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            SendMessageW(control, EM_SETSEL, 0, -1);
            self->InvalidateScroll();
            return 0;
        }
        if (message == WM_CHAR && wParam == ('A' - '@')) return 0;
    }
    const bool copyKey = message == WM_KEYDOWN && wParam == 'C' && (GetKeyState(VK_CONTROL) & 0x8000);
    const bool copyChar = message == WM_CHAR && wParam == ('C' - '@');
    if (copyKey || copyChar) {
        DWORD first{}, last{};
        if (edit) {
            SendMessageW(control, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
        }
        if (first == last) {
            if (copyKey) self->CopyAll();
            return 0;
        }
    }
    const auto result = DefSubclassProc(control, message, wParam, lParam);
    if (edit && (message == WM_KEYDOWN || message == WM_VSCROLL || message == WM_LBUTTONUP ||
                 message == WM_TIMER || (message == WM_MOUSEMOVE && (wParam & MK_LBUTTON)))) {
        self->InvalidateScroll();
    }
    if (preference && (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == BM_SETCHECK || message == WM_ENABLE)) {
        InvalidateRect(control, nullptr, FALSE);
    }
    return result;
}

LRESULT CALLBACK RecognitionWindow::Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<RecognitionWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    // WM_PAINT clears the invalid region before drawing the current layout.
    if (message == WM_ERASEBKGND) return TRUE;
    if (!self->style_.HighContrast()) {
        if (message == WM_CTLCOLORSTATIC || message == WM_CTLCOLOREDIT) {
            const bool edit = reinterpret_cast<HWND>(lParam) == self->text_;
            const auto dc = reinterpret_cast<HDC>(wParam);
            const auto background = Rgb(edit || self->originalText_.empty() ? ReadingColor : WindowColor);
            SetTextColor(dc, Rgb(edit ? ReadingText : SecondaryText));
            SetBkColor(dc, background);
            SetDCBrushColor(dc, background);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        if (message == WM_DRAWITEM && (wParam == FormatResult || wParam == CopyAllButton)) {
            self->DrawAction(*reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
            return TRUE;
        }
    }
    if (const auto styled = self->style_.Handle(message, wParam, lParam)) return *styled;
    switch (message) {
    case WM_CREATE:
        self->style_.Attach(window, CopyAllButton, WindowColor);
        self->text_ = self->style_.Control(L"EDIT", L"", WS_TABSTOP | ES_LEFT |
            ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | ES_NOHIDESEL, ResultText);
        if (!self->text_) return -1;
        InstallEditContextMenu(self->text_);
        self->style_.Control(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, ResultStatus);
        self->style_.Control(L"BUTTON", L"下次直接复制", BS_AUTOCHECKBOX | WS_TABSTOP, CopyPreference);
        self->style_.Button(L"排版", FormatResult);
        self->style_.Button(L"复制", CopyAllButton);
        for (const auto id : {ResultText, FormatResult, CopyPreference, CopyAllButton}) {
            if (const auto control = GetDlgItem(window, id)) {
                SetWindowSubclass(control, ResultShortcutProc, 1, reinterpret_cast<DWORD_PTR>(self));
            }
        }
        self->Layout(window);
        return 0;
    case WM_GETMINMAXINFO:
        self->style_.SetMinimumSize(*reinterpret_cast<MINMAXINFO*>(lParam), {348, 210});
        return 0;
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) self->Layout(window);
        return 0;
    case WM_DPICHANGED:
        self->style_.ApplyDpi(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        self->Layout(window);
        return 0;
    case WM_PAINT:
        self->DrawSurface(window);
        return 0;
    case WM_MOUSEWHEEL:
        self->ScrollWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case WM_LBUTTONDOWN: {
        const PointPx position{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (self->scrollTrack_.Contains(position)) {
            if (const auto scroll = self->ReadScroll()) {
                const bool onThumb = position.y >= scroll->thumb.top && position.y < scroll->thumb.bottom;
                self->scrollGrab_ = onThumb ? position.y - scroll->thumb.top : scroll->thumb.Height() / 2;
                SetFocus(self->text_);
                SetCapture(window);
                if (!onThumb) self->DragScroll(position.y);
                self->InvalidateScroll();
                return 0;
            }
        }
        break;
    }
    case WM_MOUSEMOVE:
        if (self->scrollGrab_) {
            self->DragScroll(GET_Y_LPARAM(lParam));
            return 0;
        }
        break;
    case WM_LBUTTONUP:
        if (self->scrollGrab_ && GetCapture() == window) {
            ReleaseCapture();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        self->scrollGrab_.reset();
        self->InvalidateScroll();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case ResultText:
            if (HIWORD(wParam) == EN_VSCROLL) self->InvalidateScroll();
            break;
        case FormatResult:
            self->ToggleFormat();
            return 0;
        case CopyPreference:
            self->ToggleCopyPreference();
            return 0;
        case CopyAllButton:
        case IDOK:
            self->CopyAll();
            return 0;
        case IDCANCEL:
            SendMessageW(window, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    case WM_CLOSE: {
        auto closed = std::move(self->closed_);
        DestroyWindow(window);
        if (closed) closed();
        return 0;
    }
    case WM_NCDESTROY:
        self->closed_ = {};
        self->text_ = nullptr;
        self->window_ = nullptr;
        self->originalText_.clear();
        self->mergedText_.clear();
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
