#include "ui/RecordingPreview.h"

#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <cwchar>

namespace screenshot {
namespace {

constexpr wchar_t PreviewClass[] = L"ScreenshotTool.RecordingPreview";
constexpr UINT ExportResult = WM_APP + 7;
constexpr UINT PlayCommand = 101;
constexpr UINT Mp4Command = 102;
constexpr UINT GifCommand = 103;
constexpr UINT WebpCommand = 104;
constexpr UINT RecordingDetails = 105;
constexpr UINT QueueDetails = 106;
constexpr UINT ExportStatus = 107;
constexpr UINT CancelExportCommand = 108;
constexpr UINT OpenLocationCommand = 109;
constexpr UINT NextCommand = 110;
constexpr UINT ExportLabel = 111;

/// Let the user choose a destination and confirm replacement of the exact target.
std::optional<std::pair<std::filesystem::path, bool>> ExportPath(HWND window, unsigned mode) {
    const wchar_t* extensions[] = {L"mp4", L"gif", L"webp"};
    winrt::com_ptr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(dialog.put())))) return {};
    const auto extension = extensions[mode];
    const auto pattern = std::wstring(L"*.") + extension;
    const COMDLG_FILTERSPEC type{extension, pattern.c_str()};
    dialog->SetFileTypes(1, &type);
    dialog->SetDefaultExtension(extension);
    dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetFileName(L"Recording");
    if (FAILED(dialog->Show(window))) return {};
    winrt::com_ptr<IShellItem> item;
    PWSTR path{};
    if (FAILED(dialog->GetResult(item.put())) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> name(path, CoTaskMemFree);
    std::filesystem::path result(path);
    result.replace_extension(std::wstring(L".") + extension);
    const bool exists = GetFileAttributesW(result.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (exists && MessageBoxW(window, L"替换已存在的文件？", L"导出", MB_YESNO | MB_DEFBUTTON2) != IDYES) return {};
    return std::pair{result, exists};
}

/// Format the actual video duration for compact display.
std::wstring DurationLabel(int64_t mediaTicks) {
    const auto seconds = static_cast<long long>(std::max<int64_t>(0, mediaTicks) / 10000000);
    wchar_t label[32]{};
    if (seconds >= 3600) {
        swprintf_s(label, L"%lld:%02lld:%02lld", seconds / 3600, seconds / 60 % 60, seconds % 60);
    } else {
        swprintf_s(label, L"%02lld:%02lld", seconds / 60, seconds % 60);
    }
    return label;
}

}

RecordingPreview::~RecordingPreview() {
    worker_.request_stop();
    if (worker_.joinable()) worker_.join();
    if (window_) DestroyWindow(window_);
}

void RecordingPreview::Show(RecordingArtifact artifact) {
    if (!current_) current_ = Item{std::move(artifact)};
    else {
        pending_.push_back(Item{std::move(artifact)});
        if (window_) {
            RefreshStatus();
            return;
        }
    }
    if (!window_) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = Proc;
        cls.hInstance = instance_;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = PreviewClass;
        RegisterClassW(&cls);
        constexpr DWORD flags = WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
        constexpr DWORD exFlags = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        const auto bounds = AppWindowBounds({536, 249}, flags, exFlags);
        window_ = CreateWindowExW(exFlags, PreviewClass, L"录屏预览", flags,
            bounds.left, bounds.top, bounds.Width(), bounds.Height(), owner_, nullptr, instance_, this);
    }
    if (!window_) return;
    RefreshStatus();
    ShowWindow(window_, SW_SHOW);
    SetForegroundWindow(window_);
    SetFocus(GetDlgItem(window_, PlayCommand));
}

/// Keep common actions together and separate ongoing export and queue controls.
void RecordingPreview::Layout(HWND window) {
    RECT client{};
    GetClientRect(window, &client);
    const auto px = [&](int dip) { return style_.Px(dip); };
    const int margin = px(16);
    const int width = std::max(1, static_cast<int>(client.right) - margin * 2);
    const auto move = [&](UINT id, int x, int y, int w, int h) {
        if (const auto control = GetDlgItem(window, id)) MoveWindow(control, x, y, std::max(1, w), h, TRUE);
    };
    move(RecordingDetails, margin, px(16), width, px(23));
    move(QueueDetails, margin, px(43), width, px(22));
    const int gap = px(8);
    const int column = std::max(1, (width - gap * 3) / 4);
    move(PlayCommand, margin, px(65), px(130), px(32));
    move(ExportLabel, margin, px(108), width, px(20));
    const UINT exports[]{Mp4Command, GifCommand, WebpCommand};
    const UINT footer[]{CancelExportCommand, OpenLocationCommand, NextCommand, IDCANCEL};
    for (int i = 0; i < 4; ++i) {
        const int x = margin + i * (column + gap);
        if (i < static_cast<int>(std::size(exports))) move(exports[i], x, px(130), column, px(34));
        move(footer[i], x, std::max(px(203), static_cast<int>(client.bottom) - px(49)), column, px(32));
    }
    move(ExportStatus, margin, px(174), width, px(22));
}

/// Reflect the selected recording and active export in the controls.
void RecordingPreview::RefreshStatus() {
    if (!window_ || !current_) return;
    const auto& artifact = current_->artifact;
    auto details = L"时长 " + DurationLabel(artifact.duration);
    details += artifact.hardware ? L"  ·  硬件编码" : L"  ·  软件编码";
    if (artifact.incomplete) details += L"  ·  录制可能不完整";
    SetDlgItemTextW(window_, RecordingDetails, details.c_str());
    const auto queue = pending_.empty() ? std::wstring{} : L"另有 " + std::to_wstring(pending_.size()) + L" 段录屏待查看";
    SetDlgItemTextW(window_, QueueDetails, queue.c_str());

    std::wstring status;
    switch (exportState_) {
    case ExportState::Idle:
        status = feedback_;
        if (status.empty() && !current_->lastExport.empty()) status = L"已保存 " + current_->lastExport.filename().wstring();
        break;
    case ExportState::ChoosingPath: status = L"请选择保存位置。"; break;
    case ExportState::SavingVideo: status = L"正在保存 MP4，请等待完成…"; break;
    case ExportState::ExportingAnimation: status = L"正在导出动图…"; break;
    case ExportState::Cancelling: status = L"正在取消导出…"; break;
    }
    SetDlgItemTextW(window_, ExportStatus, status.c_str());
    const bool idle = exportState_ == ExportState::Idle;
    for (UINT id : {PlayCommand, Mp4Command, GifCommand, WebpCommand}) {
        if (const auto control = GetDlgItem(window_, id)) EnableWindow(control, idle);
    }
    EnableWindow(GetDlgItem(window_, CancelExportCommand), exportState_ == ExportState::ExportingAnimation);
    EnableWindow(GetDlgItem(window_, OpenLocationCommand), idle && !current_->lastExport.empty());
    EnableWindow(GetDlgItem(window_, NextCommand), idle && !pending_.empty());
    EnableWindow(GetDlgItem(window_, IDCANCEL), idle);
}

/// Publish worker outcomes and keep the previous saved file available after a failure.
void RecordingPreview::FinishExport(HRESULT result) {
    if (worker_.joinable()) worker_.join();
    if (current_ && !destination_.empty()) {
        if (SUCCEEDED(result)) {
            current_->savedMp4 = current_->savedMp4 || exportState_ == ExportState::SavingVideo;
            current_->lastExport = std::move(destination_);
            feedback_ = L"已保存 " + current_->lastExport.filename().wstring();
        } else {
            feedback_ = result == E_ABORT || result == HRESULT_FROM_WIN32(ERROR_CANCELLED)
                ? L"已取消导出，可继续播放或保存原录屏。" : L"导出失败，原录屏已保留，可重试。";
        }
    }
    destination_.clear();
    exportState_ = ExportState::Idle;
    RefreshStatus();
}

/// Switch recordings without dropping the current clip when cycling the queue.
void RecordingPreview::NextRecording(bool keepCurrent) {
    if (exportState_ != ExportState::Idle || pending_.empty()) return;
    if (keepCurrent && current_) pending_.push_back(std::move(*current_));
    current_ = std::move(pending_.front());
    pending_.pop_front();
    feedback_.clear();
    RefreshStatus();
}

/// Start file export after path selection while keeping native dialogs responsive.
void RecordingPreview::Export(unsigned mode) {
    if (!current_ || exportState_ != ExportState::Idle) return;
    const auto source = current_->artifact;
    feedback_.clear();
    exportState_ = ExportState::ChoosingPath;
    RefreshStatus();
    const auto path = ExportPath(window_, mode);
    if (!window_) return;
    if (!path) {
        exportState_ = ExportState::Idle;
        RefreshStatus();
        return;
    }
    destination_ = path->first;
    exportState_ = mode == 0 ? ExportState::SavingVideo : ExportState::ExportingAnimation;
    RefreshStatus();
    if (mode != 0) SetFocus(GetDlgItem(window_, CancelExportCommand));
    try {
        worker_ = std::jthread([target = window_, artifact = source, path = *path, mode](std::stop_token stop) {
            const auto init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            HRESULT result = init;
            if (SUCCEEDED(init)) {
                try {
                    result = mode == 0 ? SaveRecording(artifact, path.first, path.second) :
                        ExportAnimation(artifact, {mode == 1 ? AnimationFormat::Gif : AnimationFormat::WebP, 15, 1280},
                                        path.first, path.second, stop);
                } catch (...) { result = E_FAIL; }
                CoUninitialize();
            }
            PostMessageW(target, ExportResult, static_cast<WPARAM>(result), 0);
        });
    } catch (...) {
        FinishExport(E_FAIL);
    }
}

/// Animation exports can be cancelled while MP4 copies finish atomically.
void RecordingPreview::RequestCancel() {
    if (exportState_ != ExportState::ExportingAnimation) return;
    exportState_ = ExportState::Cancelling;
    worker_.request_stop();
    RefreshStatus();
}

/// Protect unsaved MP4 material before releasing the current temporary recording.
void RecordingPreview::CloseCurrent() {
    if (exportState_ != ExportState::Idle) return;
    const auto window = window_;
    if (current_ && !current_->savedMp4 &&
        MessageBoxW(window, L"当前录屏尚未保存为 MP4。关闭后将清理此段临时录屏，是否继续？",
                    L"关闭录屏", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES) return;
    if (window_ != window) return;
    if (!pending_.empty()) NextRecording(false);
    else DestroyWindow(window);
}

LRESULT CALLBACK RecordingPreview::Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCCREATE) {
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    const auto self = reinterpret_cast<RecordingPreview*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wParam, lParam);
    if (const auto styled = self->style_.Handle(message, wParam, lParam)) return *styled;
    switch (message) {
    case WM_CREATE:
        self->style_.Attach(window, Mp4Command);
        self->style_.Control(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, RecordingDetails);
        self->style_.Control(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, QueueDetails);
        self->style_.Button(L"播放预览", PlayCommand);
        self->style_.Control(L"STATIC", L"保存与导出", SS_LEFT, ExportLabel);
        self->style_.Button(L"保存 MP4", Mp4Command);
        self->style_.Button(L"导出 GIF", GifCommand);
        self->style_.Button(L"导出 WebP", WebpCommand);
        self->style_.Control(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS, ExportStatus);
        self->style_.Button(L"取消导出", CancelExportCommand);
        self->style_.Button(L"打开保存位置", OpenLocationCommand);
        self->style_.Button(L"下一段录屏", NextCommand);
        self->style_.Button(L"关闭当前", IDCANCEL);
        self->Layout(window);
        return 0;
    case WM_SIZE:
        self->Layout(window);
        return 0;
    case WM_DPICHANGED:
        self->style_.ApplyDpi(HIWORD(wParam), *reinterpret_cast<const RECT*>(lParam));
        self->Layout(window);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case PlayCommand:
            if (self->current_ && self->exportState_ == ExportState::Idle &&
                reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", self->current_->artifact.Path().c_str(),
                                                       nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
                self->feedback_ = L"Windows 未能打开 MP4，可保存后用其他播放器打开。";
                self->RefreshStatus();
            }
            break;
        case IDOK:
        case Mp4Command: self->Export(0); break;
        case GifCommand: self->Export(1); break;
        case WebpCommand: self->Export(2); break;
        case CancelExportCommand: self->RequestCancel(); break;
        case OpenLocationCommand:
            if (self->current_ && self->exportState_ == ExportState::Idle && !self->current_->lastExport.empty()) {
                const auto folder = self->current_->lastExport.parent_path();
                if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", folder.c_str(),
                                                            nullptr, nullptr, SW_SHOWNORMAL)) <= 32) {
                    self->feedback_ = L"无法打开保存位置。";
                    self->RefreshStatus();
                }
            }
            break;
        case NextCommand: self->NextRecording(true); break;
        case IDCANCEL: self->CloseCurrent(); break;
        }
        return 0;
    case ExportResult:
        self->FinishExport(static_cast<HRESULT>(wParam));
        return 0;
    case WM_CLOSE:
        self->CloseCurrent();
        return 0;
    case WM_NCDESTROY:
        self->worker_.request_stop();
        if (self->worker_.joinable()) self->worker_.join();
        self->current_.reset();
        self->pending_.clear();
        self->exportState_ = ExportState::Idle;
        self->destination_.clear();
        self->feedback_.clear();
        self->window_ = nullptr;
        break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}
