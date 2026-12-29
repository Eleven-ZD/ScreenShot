#include "Phase2TestKit.h"
#include "capture/ElementHitTest.h"
#include "graphics/ImageRenderer.h"

#include <algorithm>
#include <iostream>

using namespace screenshot;
using namespace phase2;

namespace {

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
            {"SelectionPathEvenOdd", SelectionPathEvenOdd}, {"MaskRebase", MaskRebase}, {"ElementHitStale", ElementHitStale}};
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
