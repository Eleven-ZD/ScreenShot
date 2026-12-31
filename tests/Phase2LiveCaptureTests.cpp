#include "Phase2TestKit.h"
#include "app/LiveCaptureSession.h"
#include "editor/AnnotationDocument.h"

using namespace screenshot;
namespace phase2 {
namespace {

void LiveRegionValidation() {
    DesktopTopology desktop;
    desktop.monitors={{{},{-10,0,0,10},96},{{},{0,0,10,10},96}};
    Check(std::holds_alternative<LiveCaptureRequest>(MakeLiveRequest(desktop,{-9,2,-2,7},nullptr)),"single monitor ROI");
    Check(std::holds_alternative<Failure>(MakeLiveRequest(desktop,{-2,2,2,7},nullptr)),"cross-monitor ROI");
    constexpr RectPx windows[]={{0,0,4,4}};
    const auto mask=SelectionMask::FromWindows(windows,{0,0,9,9});
    Check(std::holds_alternative<Failure>(MakeLiveRequest(desktop,{0,0,4,4},&mask)),"shaped ROI");
}

void LiveQueueBackpressure() {
    LiveFrameSlot slot;
    for (int i=0;i!=150;++i) slot.Publish(i,Solid(1,1,{static_cast<uint8_t>(i),0,0,255}));
    Check(slot.pending->first==149 && slot.pending->second.Pixel({0,0}).blue==149,"latest-only queue");
}

void LiveTerminalOnce() {
    std::optional<HRESULT> code;
    Check(MarkLiveEnd(code,E_FAIL) && !MarkLiveEnd(code,S_OK) && code==E_FAIL,"terminal status is immutable");
}

void LiveModeCancelRestoresDocument() {
    auto base=std::make_shared<const CpuImage>(Solid(10,10,{1,2,3,255}));
    AnnotationDocument document(base,{1,1,8,8});
    Annotation annotation; annotation.points={{2,2},{4,5}};
    const auto id=document.Add(annotation);
    const auto revision = document.Revision();
    std::optional<HRESULT> state;
    MarkLiveEnd(state,E_ABORT);
    const auto view=document.Freeze();
    Check(view.crop==RectPx{1,1,8,8} && view.annotations[0]->id==id &&
          document.Revision() == revision && document.Undo(),"cancel kept editor revision");
}

}
void AddLiveCaptureTests(std::vector<Test>& out) {
    out.insert(out.end(),{{"LiveRegionValidation",LiveRegionValidation},{"LiveQueueBackpressure",LiveQueueBackpressure},
                          {"LiveTerminalOnce",LiveTerminalOnce},{"LiveModeCancelRestoresDocument",LiveModeCancelRestoresDocument}});
}
}
