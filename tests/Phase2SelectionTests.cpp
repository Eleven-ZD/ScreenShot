#include "Phase2TestKit.h"
#include "editor/SelectionInteraction.h"
#include "editor/AnnotationDocument.h"
#include "capture/ElementHitTest.h"
#include "graphics/ImageRenderer.h"

#include <algorithm>
#include <iostream>

using namespace screenshot;
using namespace phase2;

namespace {

/// Revert a complete contour or a window toggle before committing the selection.
void SelectionDraftUndo() {
    SelectionInteraction draft;
    const RectPx bounds{0, 0, 100, 100};
    draft.Reset(SelectionMode::Freeform);
    draft.Press({10, 10});
    draft.Move({60, 10});
    draft.Move({60, 60});
    draft.Release({10, 60}, {});
    Check(draft.Mask(bounds) != nullptr, "committed freeform");
    draft.Press({15, 15});
    draft.Move({50, 15});
    Check(draft.CancelStroke() && draft.Mask(bounds) != nullptr, "cancel keeps previous contour");
    Check(draft.Undo() && !draft.Mask(bounds), "undo removes the committed contour");

    draft.Reset(SelectionMode::MultiWindow);
    draft.Release({}, {2, 2, 50, 50});
    draft.Release({}, {2, 2, 50, 50});
    Check(!draft.Mask(bounds) && draft.Undo() && draft.Mask(bounds), "undo restores a toggled window");
    Check(draft.Undo() && !draft.Mask(bounds), "undo removes the first window");
}

/// Check monitor-coordinate restoration and bounded single-pixel crop adjustments.
void RepeatRegionAndKeyboardNudge() {
    constexpr RectPx desktop{-1920, -120, 1920, 1080};
    constexpr RectPx source{0, 0, 3840, 1200};
    const auto remembered = RestoreRegion({-460, -28, 150, 266}, desktop);
    Check(remembered == RectPx{1460, 92, 2070, 386}, "cross-monitor region must move to image coordinates");
    Check(!RestoreRegion({-2000, 0, -1700, 200}, desktop), "do not silently clip a saved region");
    Check(NudgeCrop(*remembered, {1, -1}, source, false) == RectPx{1461, 91, 2071, 385}, "one image pixel");
    Check(NudgeCrop(*remembered, {10, -10}, source, true) == RectPx{1460, 92, 2080, 376}, "resize the far corner");
    Check(NudgeCrop({0, 0, 8, 8}, {-10, -10}, source, false) == RectPx{0, 0, 8, 8}, "clamp movement");
    Check(NudgeCrop({0, 0, 8, 8}, {-10, -10}, source, true) == RectPx{0, 0, 1, 1}, "keep a nonempty crop");
}

/// Editing a duplicated mark must preserve the original and remain reversible.
void AnnotationEditsPreserveHistory() {
    const auto source = std::make_shared<const CpuImage>(Solid(64, 64, {24, 24, 24, 255}));
    const RectPx crop{0, 0, 64, 64};
    AnnotationDocument document(source, crop);
    Annotation mark;
    mark.tool = AnnotationTool::Text;
    mark.points = {{20, 20}};
    mark.text = L"A";
    const auto original = document.Add(mark);

    MoveAnnotation(mark, ConstrainAnnotationOffset(AnnotationBounds(mark), crop, {-30, 10}));
    const auto copy = document.Add(mark);
    Check(copy != original && document.Find(original)->points.front() == PointPx{20, 20}, "independent copy");
    const auto copiedBounds = AnnotationBounds(*document.Find(copy));
    Check(copiedBounds.left == crop.left && copiedBounds.bottom == crop.bottom, "offset stops at crop boundary");
    mark.text = L"B";
    mark.width = 4;
    Check(document.Replace(copy, mark) && document.Find(copy)->text == L"B", "applied a text and style edit");
    Check(document.Undo() && document.Find(copy)->text == L"A", "undo restores the copy's text");
    Check(document.Undo() && !document.Find(copy) && document.Find(original)->text == L"A", "undo removes the copy");
    Check(document.Redo() && document.Redo() && document.Find(copy)->width == 4, "redo restores the edited copy");
}

void SelectionMaskUnion() {
    constexpr RectPx input[] = {{0,0,6,6}, {4,4,9,9}};
    const auto mask = SelectionMask::FromWindows(input, {0,0,10,10});
    Check(mask.Contains({4,4}) && mask.Contains({8,8}) && !mask.Contains({0,8}), "union must preserve overlap and gaps");
}

void SelectionPathEvenOdd() {
    auto built = SelectionMask::FromPath({{0,0},{8,8},{0,8},{8,0}}, {0,0,8,8});
    Check(std::holds_alternative<SelectionMask>(built), "self-intersecting path");
    const auto mask = std::make_shared<const SelectionMask>(std::get<SelectionMask>(std::move(built)));
    Check(mask->Contains({3,1}) && !mask->Contains({0,3}), "even-odd rule");
    const auto base = std::make_shared<const CpuImage>(Solid(8,8,{15,20,25,255}));
    auto mark = std::make_shared<Annotation>();
    mark->tool = AnnotationTool::Number;
    mark->points = {{3,3}};
    mark->text = L"1";
    GraphicsDevice device;
    device.Ensure();
    auto result = ImageRenderer(device).RenderSdr({base, {0,0,8,8}, {mark}, mask});
    Check(std::holds_alternative<CpuImage>(result), "mask render failed");
    const auto& pixels = std::get<CpuImage>(result);
    Check(pixels.Pixel({0,3}).alpha == 0 && pixels.Pixel({3,1}).alpha != 0, "annotation leaked outside mask");
}

void MaskRebase() {
    constexpr RectPx source[] = {{-7,-3,2,4}};
    const auto result = SelectionMask::FromWindows(source, {-9,-9,9,9}).Rebase({-7,-3});
    Check(result.Bounds() == RectPx{0,0,9,7} && result.Contains({0,0}), "negative-origin pin rebase");
}

void ElementHitStale() {
    const ElementHitRequest active{8,5,{reinterpret_cast<HWND>(1),123,{0,0,20,20}},{5,5}};
    ElementHitResult result{active, RectPx{0,0,10,10}};
    Check(AcceptElementHit(active, result), "same request");
    --result.request.sequence;
    Check(!AcceptElementHit(active, result), "old request");
    result.request = active;
    ++result.request.pointer.x;
    Check(!AcceptElementHit(active, result), "stale mouse pointer");
    result.request = active;
    --result.request.session;
    Check(!AcceptElementHit(active, result), "stale session");
}

}

int main(int argc, char** argv) {
    winrt::init_apartment();
    try {
        std::vector<Test> cases{{"SelectionMaskUnion", SelectionMaskUnion},
            {"SelectionDraftUndo", SelectionDraftUndo}, {"RepeatRegionAndKeyboardNudge", RepeatRegionAndKeyboardNudge},
            {"AnnotationEditsPreserveHistory", AnnotationEditsPreserveHistory}, {"SelectionPathEvenOdd", SelectionPathEvenOdd}, {"MaskRebase", MaskRebase}, {"ElementHitStale", ElementHitStale}};
        AddPinTests(cases); AddRecognitionTests(cases); AddLiveCaptureTests(cases); AddScrollTests(cases); AddRecordingTests(cases);
        const std::string_view name = argc == 2 ? argv[1] : "";
        const auto found = std::ranges::find(cases, name, &Test::first);
        Check(found != cases.end(), "unknown test name");
        found->second();
        winrt::uninit_apartment();
        return 0;
    } catch (const winrt::hresult_error& e) { std::cerr << winrt::to_string(e.message()) << '\n'; }
      catch (const std::exception& e) { std::cerr << e.what() << '\n'; }
    winrt::uninit_apartment();
    return 1;
}
