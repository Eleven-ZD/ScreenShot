#include "recording/RecordingClock.h"

#include <algorithm>

namespace screenshot {

MediaTimestamp RecordingClock::VideoAt(uint64_t frame) const noexcept {
    const auto from = static_cast<int64_t>(frame * 10000000ull / fps_);
    const auto to = static_cast<int64_t>((frame + 1) * 10000000ull / fps_);
    return {from, to - from};
}

int64_t RecordingClock::AudioAt(int64_t sample) noexcept { return sample * 10000000 / 48000; }

PointPx RecordingExtent(RectPx capture) noexcept {
    if (capture.Empty()) return {};
    const auto scale = std::min({1., 1920.0 / capture.Width(), 1080.0 / capture.Height()});
    return {std::max(2, static_cast<int>(capture.Width() * scale) & ~1),
            std::max(2, static_cast<int>(capture.Height() * scale) & ~1)};
}

}
