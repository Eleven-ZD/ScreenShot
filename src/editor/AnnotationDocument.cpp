#include "editor/AnnotationDocument.h"

#include <algorithm>
#include <cwchar>

namespace screenshot {

RectPx AnnotationBounds(const Annotation& annotation) noexcept {
    RectPx bounds;
    for (const auto point : annotation.points) {
        bounds = Unite(bounds, RectPx{point.x, point.y, point.x + 1, point.y + 1});
    }
    if (annotation.tool == AnnotationTool::Text && annotation.points.size() == 1 && !bounds.Empty()) {
        const auto size = static_cast<int>(std::max(14.0f, annotation.width * 6));
        bounds.right += static_cast<int>(annotation.text.size()) * size;
        bounds.bottom += size * 2;
    }
    if (annotation.tool == AnnotationTool::Number && !bounds.Empty()) {
        const auto radius = static_cast<int>(std::max(10.0f, annotation.width * 4));
        bounds = {bounds.left - radius, bounds.top - radius, bounds.right + radius, bounds.bottom + radius};
    }
    return bounds;
}

void MoveAnnotation(Annotation& annotation, PointPx delta) noexcept {
    for (auto& point : annotation.points) {
        point.x += delta.x;
        point.y += delta.y;
    }
}

PointPx ConstrainAnnotationOffset(RectPx bounds, RectPx crop, PointPx offset) noexcept {
    if (bounds.Empty() || crop.Empty()) return {};
    return {std::clamp(offset.x, std::min(0, crop.left - bounds.left), std::max(0, crop.right - bounds.right)),
            std::clamp(offset.y, std::min(0, crop.top - bounds.top), std::max(0, crop.bottom - bounds.bottom))};
}

AnnotationDocument::AnnotationDocument(ImageSource source, RectPx crop,
                                       std::shared_ptr<const SelectionMask> mask,
                                       std::vector<std::shared_ptr<const Annotation>> initial)
    : source_(std::move(source)), mask_(std::move(mask)),
      history_{{Intersect(crop, ImageBounds(source_)), std::move(initial), 0}} {
    for (const auto& annotation : history_.front().annotations) {
        nextId_ = std::max(nextId_, annotation->id + 1);
        if (annotation->tool == AnnotationTool::Number && !annotation->text.empty() && annotation->text.size() <= 9 &&
            std::ranges::all_of(annotation->text, [](wchar_t letter) { return letter >= L'0' && letter <= L'9'; })) {
            nextNumber_ = std::max<uint64_t>(nextNumber_, std::wcstoull(annotation->text.c_str(), nullptr, 10) + 1);
        }
    }
}

AnnotationId AnnotationDocument::Add(Annotation annotation) {
    annotation.id = nextId_++;
    const auto id = annotation.id;
    if (annotation.tool == AnnotationTool::Number && annotation.text.empty()) {
        annotation.text = std::to_wstring(nextNumber_++);
    }
    auto state = history_[cursor_];
    state.annotations.push_back(std::make_shared<const Annotation>(std::move(annotation)));
    Record(std::move(state));
    return id;
}

bool AnnotationDocument::Replace(AnnotationId id, Annotation annotation) {
    auto state = history_[cursor_];
    const auto it = std::ranges::find_if(state.annotations, [id](const auto& item) { return item->id == id; });
    if (it == state.annotations.end()) {
        return false;
    }
    annotation.id = id;
    *it = std::make_shared<const Annotation>(std::move(annotation));
    Record(std::move(state));
    return true;
}

bool AnnotationDocument::Remove(AnnotationId id) {
    auto state = history_[cursor_];
    if (!std::erase_if(state.annotations, [id](const auto& item) { return item->id == id; })) {
        return false;
    }
    Record(std::move(state));
    return true;
}

bool AnnotationDocument::SetCrop(RectPx crop) {
    crop = Intersect(crop, mask_ ? mask_->Bounds() : ImageBounds(source_));
    if (crop.Empty() || crop == history_[cursor_].crop) {
        return false;
    }
    auto state = history_[cursor_];
    state.crop = crop;
    Record(std::move(state));
    return true;
}

bool AnnotationDocument::Undo() {
    if (!CanUndo()) {
        return false;
    }
    --cursor_;
    return true;
}

bool AnnotationDocument::Redo() {
    if (!CanRedo()) {
        return false;
    }
    ++cursor_;
    return true;
}

std::shared_ptr<const Annotation> AnnotationDocument::Find(AnnotationId id) const {
    const auto& annotations = history_[cursor_].annotations;
    const auto found = std::ranges::find_if(annotations, [id](const auto& item) { return item->id == id; });
    return found == annotations.end() ? nullptr : *found;
}

DocumentView AnnotationDocument::Freeze() const {
    const auto& state = history_[cursor_];
    return {source_, state.crop, state.annotations, mask_};
}

void AnnotationDocument::Record(State state) {
    state.revision = nextRevision_++;
    history_.resize(cursor_ + 1);
    history_.push_back(std::move(state));
    if (history_.size() > 101) {
        history_.erase(history_.begin());
    }
    cursor_ = history_.size() - 1;
}

}
