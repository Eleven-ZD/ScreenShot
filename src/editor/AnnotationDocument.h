#pragma once

#include "graphics/ImageTypes.h"
#include "editor/CaptureAppearance.h"
#include "editor/SelectionMask.h"

#include <optional>

namespace screenshot {

using AnnotationId = uint64_t;

enum class AnnotationTool { Rectangle, Ellipse, Arrow, Pen, Highlighter, Text, Number, Mosaic };
enum class StrokePattern { Solid, Dash, Dot };
enum class ArrowEnds { End, Start, Both };

/// Parameters captured when a new annotation is created.
struct AnnotationParameters {
    Bgra8 color{45, 128, 248, 255};
    float width{3.0f};
    unsigned mosaicBlock{12};
    StrokePattern stroke{StrokePattern::Solid};
    ArrowEnds arrowEnds{ArrowEnds::End};
    bool operator==(const AnnotationParameters&) const = default;
};

struct Annotation {
    AnnotationId id{};
    AnnotationTool tool{AnnotationTool::Rectangle};
    Bgra8 color{45, 128, 248, 255};
    float width{3.0f};
    std::vector<PointPx> points;
    std::wstring text;
    unsigned mosaicBlock{12};
    StrokePattern stroke{StrokePattern::Solid};
    ArrowEnds arrowEnds{ArrowEnds::End};
};

/// Return the approximate image-space bounds used by selection hit tests.
RectPx AnnotationBounds(const Annotation& annotation) noexcept;
/// Translate an annotation in image pixels without changing its ID.
void MoveAnnotation(Annotation& annotation, PointPx delta) noexcept;
/// Limit a keyboard move using the annotation bounds and the visible crop.
PointPx ConstrainAnnotationOffset(RectPx bounds, RectPx crop, PointPx offset) noexcept;

/// Immutable revision used by preview and asynchronous output.
struct DocumentView {
    ImageSource source;
    RectPx crop;
    std::vector<std::shared_ptr<const Annotation>> annotations;
    std::shared_ptr<const SelectionMask> mask;
    CaptureAppearance appearance{};
};

/// Edit annotations and crop history while sharing the original pixels.
class AnnotationDocument {
public:
    explicit AnnotationDocument(ImageSource source, RectPx crop,
                                std::shared_ptr<const SelectionMask> mask = {},
                                std::vector<std::shared_ptr<const Annotation>> initial = {});

    AnnotationId Add(Annotation annotation);
    bool Replace(AnnotationId id, Annotation annotation);
    bool Remove(AnnotationId id);
    bool SetCrop(RectPx crop);
    const SelectionMask* Mask() const noexcept { return mask_.get(); }
    uint64_t Revision() const noexcept { return history_[cursor_].revision; }
    bool CanUndo() const noexcept { return cursor_ != 0; }
    bool CanRedo() const noexcept { return cursor_ + 1 < history_.size(); }
    bool Undo();
    bool Redo();
    /// Capture the current revision before handing it to another thread.
    /// Retrieve the current immutable version of an annotation.
    std::shared_ptr<const Annotation> Find(AnnotationId id) const;
    DocumentView Freeze() const;

private:
    struct State {
        RectPx crop;
        std::vector<std::shared_ptr<const Annotation>> annotations;
        uint64_t revision{};
    };

    void Record(State state);

    ImageSource source_;
    std::shared_ptr<const SelectionMask> mask_;
    std::vector<State> history_;
    size_t cursor_{};
    AnnotationId nextId_{1};
    uint64_t nextNumber_{1};
    uint64_t nextRevision_{1};
};

}
