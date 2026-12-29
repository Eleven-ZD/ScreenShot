#pragma once

#include "core/Geometry.h"

namespace screenshot {

struct MediaTimestamp { int64_t time{}; int64_t duration{}; };

/// Media Foundation and both capture sources use 100 ns units.
class RecordingClock {
public:
    explicit RecordingClock(int64_t origin = 0, unsigned fps = 30) : origin_(origin), fps_(fps ? fps : 30) {}
    MediaTimestamp VideoAt(uint64_t frame) const noexcept;
    int64_t RelativeToStart(int64_t qpc) const noexcept { return qpc - origin_; }
    static int64_t AudioAt(int64_t sample) noexcept;
private:
    int64_t origin_;
    unsigned fps_;
};

PointPx RecordingExtent(RectPx capture) noexcept;

}
