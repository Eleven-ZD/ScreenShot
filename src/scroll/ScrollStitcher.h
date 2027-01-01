#pragma once

#include "graphics/ImageTypes.h"

namespace screenshot {

enum class ScrollDirection { Vertical, Horizontal };
enum class StitchKind { Appended, Revisited, Unchanged, Ambiguous, NoOverlap };
struct StitchResult { StitchKind kind; int shift{}; int fixedLeading{}; int fixedTrailing{}; };

/// Compare along one axis. Inspect does not advance the reference until storage commits.
class ScrollStitcher {
public:
    explicit ScrollStitcher(ScrollDirection direction) : direction_(direction) {}
    StitchResult Inspect(const CpuImage& viewport) const;
    void Accept(CpuImage viewport) { previous_ = std::move(viewport); }
    StitchResult Push(const CpuImage& viewport);

private:
    ScrollDirection direction_;
    CpuImage previous_;
};

}
