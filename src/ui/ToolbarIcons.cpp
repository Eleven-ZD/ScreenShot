#include "ui/ToolbarIcons.h"
#include "ui/AnnotationToolbar.h"

namespace screenshot {
namespace {

class LucideFontResource {
public:
    LucideFontResource() {
        const auto module = GetModuleHandleW(nullptr);
        const auto resource = FindResourceW(module, L"LUCIDE_ICON_FONT", RT_RCDATA);
        if (!resource) return;
        const auto size = SizeofResource(module, resource);
        const auto data = LockResource(LoadResource(module, resource));
        DWORD count{};
        if (data && size) handle_ = AddFontMemResourceEx(data, size, nullptr, &count);
    }

    ~LucideFontResource() {
        if (handle_) RemoveFontMemResourceEx(handle_);
    }

    explicit operator bool() const noexcept { return handle_ != nullptr; }

private:
    HANDLE handle_{};
};

}

HFONT CreateToolbarIconFont(int pixelSize) {
    static const LucideFontResource resource;
    if (!resource) return nullptr;
    return CreateFontW(-pixelSize, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"lucide");
}

// Codepoints from lucide-static 0.562.0, font/lucide.css.
ToolbarGlyph ToolbarIcon(EditorAction action) noexcept {
    switch (action) {
    case EditorAction::Select:               break;
    case EditorAction::Rectangle:            return ToolbarGlyph{0xe376}; // rectangle-horizontal
    case EditorAction::Ellipse:              return ToolbarGlyph{0xe076}; // circle
    case EditorAction::Arrow:                return ToolbarGlyph{0xe04d}; // arrow-up-right
    case EditorAction::Pen:                  return ToolbarGlyph{0xe1f9}; // pencil
    case EditorAction::Highlighter:          return ToolbarGlyph{0xe0f4}; // highlighter
    case EditorAction::Text:
    case EditorAction::EditAnnotationText:   return ToolbarGlyph{0xe198}; // type
    case EditorAction::Number:               return ToolbarGlyph{0xe1d1}; // list-ordered
    case EditorAction::Mosaic:               return ToolbarGlyph{0xe0e9}; // grid-3x3
    case EditorAction::Undo:                 return ToolbarGlyph{0xe2a1}; // undo-2
    case EditorAction::Redo:                 return ToolbarGlyph{0xe2a0}; // redo-2
    case EditorAction::Copy:                 return ToolbarGlyph::Copy;
    case EditorAction::Save:                 return ToolbarGlyph{0xe14d}; // save
    case EditorAction::QuickSave:            return ToolbarGlyph{0xe0b2}; // download
    case EditorAction::Pin:
    case EditorAction::NewPin:               return ToolbarGlyph{0xe259}; // pin
    case EditorAction::Recognize:            return ToolbarGlyph{0xe538}; // scan-text
    case EditorAction::ScanCode:             return ToolbarGlyph{0xe1df}; // qr-code
    case EditorAction::Scroll:               return ToolbarGlyph{0xe58a}; // rows-3
    case EditorAction::Record:               return ToolbarGlyph{0xe1a5}; // video
    case EditorAction::RecordWithAudio:      return ToolbarGlyph{0xe55a}; // audio-lines
    case EditorAction::Close:
    case EditorAction::CancelRecognition:   return ToolbarGlyph{0xe1b2}; // x
    case EditorAction::DeleteAnnotation:     return ToolbarGlyph{0xe28f}; // eraser
    case EditorAction::DuplicateAnnotation:  return ToolbarGlyph{0xe3fd}; // copy-plus
    case EditorAction::RecognizeCopy:
    case EditorAction::CopyRecognizedText:  return ToolbarGlyph{0xe225}; // clipboard-copy
    case EditorAction::Reselect:             return ToolbarGlyph{0xe148}; // rotate-ccw
    case EditorAction::SelectRecognizedText: return ToolbarGlyph{0xe3de}; // text-select
    case EditorAction::ViewRecognizedText:   return ToolbarGlyph{0xe0cc}; // file-text
    case EditorAction::ExitRecognition:    return ToolbarGlyph::ArrowLeft;
    }
    return {};
}

ToolbarGlyph ArrowIcon(ArrowEnds ends) noexcept {
    if (ends == ArrowEnds::Both) return ToolbarGlyph::ArrowBoth;
    return ends == ArrowEnds::Start ? ToolbarGlyph::ArrowLeft : ToolbarGlyph::ArrowRight;
}

bool DrawToolbarGlyph(HDC dc, HFONT font, ToolbarGlyph glyph, RECT bounds) {
    const auto character = static_cast<wchar_t>(glyph);
    if (!font || !character) return false;
    const auto previous = SelectObject(dc, font);
    const bool drawn = DrawTextW(dc, &character, 1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE) != 0;
    SelectObject(dc, previous);
    return drawn;
}

}
