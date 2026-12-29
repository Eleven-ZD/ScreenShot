#pragma once

#include "graphics/ImageTypes.h"
#include "editor/SelectionMask.h"

#include <optional>

namespace screenshot {

using AnnotationId = uint64_t;

enum class AnnotationTool { Rectangle, Ellipse, Arrow, Pen, Highlighter, Text, Number, Mosaic };

struct Annotation {
    AnnotationId id{};
    AnnotationTool tool{AnnotationTool::Rectangle};
    Bgra8 color{45, 128, 248, 255};
    float width{3.0f};
    std::vector<PointPx> points;
    std::wstring text;
};

/// Return the approximate image-space bounds used by selection hit tests.
RectPx AnnotationBounds(const Annotation& annotation) noexcept;
/// Translate an annotation in image pixels without changing its ID.
void MoveAnnotation(Annotation& annotation, PointPx delta) noexcept;

/// Immutable revision used by preview and asynchronous output.
struct DocumentView {
    ImageSource source;
    RectPx crop;
    std::vector<std::shared_ptr<const Annotation>> annotations;
    std::shared_ptr<const SelectionMask> mask;
};

/// Edit annotations and crop history while sharing the original pixels.
class AnnotationDocument {
public:
    explicit AnnotationDocument(ImageSource source, RectPx crop,
                                std::shared_ptr<const SelectionMask> mask = {});

    AnnotationId Add(Annotation annotation);
    bool Replace(AnnotationId id, Annotation annotation);
    bool Remove(AnnotationId id);
    bool SetCrop(RectPx crop);
    bool Undo();
    bool Redo();
    /// Capture the current revision before handing it to another thread.
    DocumentView Freeze() const;

private:
    struct State {
        RectPx crop;
        std::vector<std::shared_ptr<const Annotation>> annotations;
    };

    void Record(State state);

    ImageSource source_;
    std::shared_ptr<const SelectionMask> mask_;
    std::vector<State> history_;
    size_t cursor_{};
    AnnotationId nextId_{1};
    uint64_t nextNumber_{1};
};

}
