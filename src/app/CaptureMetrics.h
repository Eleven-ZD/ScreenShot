#pragma once

#include "core/Result.h"

#include <filesystem>
#include <vector>

namespace screenshot {

struct CaptureTiming {
    int64_t hotkey{};
    int64_t firstPresent{};
    int64_t inputReady{};
};

/// Compute the nearest-rank 95th percentile of the recorded samples.
double CaptureP95(std::vector<double> samples);
int64_t CaptureClock() noexcept;

class CaptureMetrics {
public:
    void Record(CaptureTiming timing);
    /// Write the opt-in timing sample report without storing screenshot content.
    HRESULT WriteReport(const std::filesystem::path& path) const;
    bool Empty() const noexcept { return timings_.empty(); }

private:
    std::vector<CaptureTiming> timings_;
};

}
