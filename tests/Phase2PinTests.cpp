#include "Phase2TestKit.h"
#include "ui/PinContent.h"
#include "ui/PinHistory.h"

using namespace screenshot;
namespace phase2 {
namespace {

void PinClipboardTypes() {
    Check(ParsePinColor(L"#79E") == Bgra8{238,153,119,255}, "short hex");
    Check(ParsePinColor(L" rgb(8, 77, 156) ") == Bgra8{156,77,8,255}, "rgb");
    Check(!ParsePinColor(L"rgb(256,0,3)") && !ParsePinColor(L"普通文本"), "invalid colors remain text");
}

void PinQuarterTurn() {
    auto input = Solid(3,2,{1,2,3,255});
    Put(input,2,0,{9,10,11,255});
    auto clockwise = RotatePinImage(input,1);
    Check(clockwise.width == 2 && clockwise.height == 3 && clockwise.Pixel({1,2}) == Bgra8{9,10,11,255},"clockwise orientation");
    Check(RotatePinImage(clockwise,-1).bytes == input.bytes,"rotate and undo");
}

ClosedPin Pin(int index) {
    return {{std::make_shared<const CpuImage>(Solid(2,2,{1,2,3,255})),{},{}},{{index,0}}};
}

void PinRestoreOrder() {
    PinHistory history;
    history.Remember(Pin(1));
    history.Remember(Pin(2));
    Check(history.Newest()->view.position.x == 2 && history.Newest()->view.position.x == 2, "peek preserves candidate");
    history.PopNewest();
    Check(history.Newest()->view.position.x == 1, "restore uses LIFO");
}

void PinHistoryBudget() {
    PinHistory history(32);
    for (int i=0; i<11; ++i) history.Remember(Pin(i));
    Check(history.Newest()->view.position.x == 10,"newest");
    history.PopNewest();
    Check(history.Newest()->view.position.x == 9,"second newest");
    history.PopNewest();
    Check(!history.Newest(),"pixel budget");
}

}
void AddPinTests(std::vector<Test>& out) {
    out.insert(out.end(), {{"PinClipboardTypes",PinClipboardTypes},{"PinQuarterTurn",PinQuarterTurn},
        {"PinRestoreOrder",PinRestoreOrder},{"PinHistoryBudget",PinHistoryBudget}});
}
}
