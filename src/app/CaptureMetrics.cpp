#include "app/CaptureMetrics.h"

#include "io/AtomicFile.h"

#include <algorithm>
#include <fstream>

namespace screenshot {

double CaptureP95(std::vector<double> samples) {
    if (samples.empty()) {
        return 0;
    }
    std::ranges::sort(samples);
    const auto rank = (samples.size() * 95 + 99) / 100;
    return samples[rank - 1];
}

int64_t CaptureClock() noexcept {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return counter.QuadPart;
}

void CaptureMetrics::Record(CaptureTiming timing) {
    if (timing.hotkey > 0 && timing.firstPresent >= timing.hotkey && timing.inputReady >= timing.hotkey &&
        timings_.size() < 4096) {
        timings_.push_back(timing);
    }
}

HRESULT CaptureMetrics::WriteReport(const std::filesystem::path& path) const {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        return HRESULT_FROM_WIN32(error.value());
    }
    auto file = AtomicFile::Create(path);
    if (const auto* failure = std::get_if<Failure>(&file)) {
        return failure->code;
    }
    auto& outputFile = std::get<AtomicFile>(file);
    std::ofstream output(outputFile.TempPath());
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    if (frequency.QuadPart <= 0) {
        return E_FAIL;
    }
    output << "sample,first_present_ms,input_ready_ms,interactive_ms\n";
    std::vector<double> warm;
    for (size_t i = 0; i < timings_.size(); ++i) {
        const auto& timing = timings_[i];
        const auto toMs = [&](int64_t ticks) {
            return static_cast<double>(ticks - timing.hotkey) * 1000.0 / static_cast<double>(frequency.QuadPart);
        };
        const double presented = toMs(timing.firstPresent);
        const double ready = toMs(timing.inputReady);
        const double interactive = std::max(presented, ready);
        output << i + 1 << ',' << presented << ',' << ready << ',' << interactive << '\n';
        if (i > 0) {
            warm.push_back(interactive);
        }
    }
    if (!warm.empty()) {
        output << "warm_p95_ms,,," << CaptureP95(std::move(warm)) << '\n';
    }
    output.close();
    return output ? outputFile.Commit(true) : E_FAIL;
}

}
