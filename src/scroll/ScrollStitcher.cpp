#include "scroll/ScrollStitcher.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace screenshot {
namespace {

int Luma(const CpuImage& image, ScrollDirection direction, int along, int across) {
    const auto color = image.Pixel(direction == ScrollDirection::Vertical
        ? PointPx{across, along} : PointPx{along, across});
    return (77 * color.red + 150 * color.green + 29 * color.blue) >> 8;
}

int LineError(const CpuImage& first, const CpuImage& second, ScrollDirection direction,
              int firstLine, int secondLine, int thickness) {
    int total{};
    constexpr int samples = 10;
    for (int i = 0; i < samples; ++i) {
        const int x = (i * 2 + 1) * thickness / (samples * 2);
        total += std::abs(Luma(first, direction, firstLine, x) - Luma(second, direction, secondLine, x));
    }
    return total;
}

}

StitchResult ScrollStitcher::Inspect(const CpuImage& viewport) const {
    if (!viewport.Valid()) return {StitchKind::NoOverlap};
    if (!previous_.Valid()) return {StitchKind::Appended};
    if (previous_.width != viewport.width || previous_.height != viewport.height) return {StitchKind::NoOverlap};
    const bool vertical = direction_ == ScrollDirection::Vertical;
    const int extent = vertical ? viewport.height : viewport.width;
    const int thickness = vertical ? viewport.width : viewport.height;
    int first = 0;
    int end = extent;
    while (first < end && LineError(previous_, viewport, direction_, first, first, thickness) < 5) ++first;
    if (first == end) return {StitchKind::Unchanged};
    while (end > first && LineError(previous_, viewport, direction_, end - 1, end - 1, thickness) < 5) --end;
    const int minimum = std::max(6, extent / 8);
    double best = std::numeric_limits<double>::max();
    double second = best;
    int shift{};
    for (int delta = 1; delta <= end - first - minimum; ++delta) {
        const int overlap = end - first - delta;
        const int count = std::min(24, overlap);
        int forward{};
        int backward{};
        for (int i = 0; i < count; ++i) {
            const int line = first + (i * 2 + 1) * overlap / (count * 2);
            forward += LineError(previous_, viewport, direction_, line + delta, line, thickness);
            backward += LineError(previous_, viewport, direction_, line, line + delta, thickness);
        }
        const auto consider = [&](int candidate, int error) {
            const double average = error / (count * 10.0);
            if (average < best) {
                second = best;
                best = average;
                shift = candidate;
            } else if (average < second) second = average;
        };
        consider(delta, forward);
        consider(-delta, backward);
    }
    if (!shift || best > 14.0) return {StitchKind::NoOverlap};
    if (second - best < 1.1) return {StitchKind::Ambiguous};
    return {StitchKind::Appended, shift, first, extent - end};
}

StitchResult ScrollStitcher::Push(const CpuImage& viewport) {
    const auto result = Inspect(viewport);
    if (result.kind == StitchKind::Appended) Accept(viewport);
    return result;
}

}
