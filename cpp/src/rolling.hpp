// Rolling window statistics for sustained write-rate detection.
// Maintains two windows: 60 seconds (short) and 5 minutes (long).
// Rates are full-window averages: rate = delta_bytes / window_secs.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace swc::rolling {

struct RollingStat {
    std::string name;
    uint64_t delta_60 = 0;
    uint64_t delta_300 = 0;
    double rate_60 = 0.0;
    double rate_300 = 0.0;
};

// Rolling window tracker for multiple processes.
class RollingWindow {
public:
    RollingWindow() = default;

    void reset();

    // Observes a new sample of (name, total_write_bytes) at now_secs.
    // Returns per-process delta since last sample for each process that changed.
    std::vector<std::pair<std::string, uint64_t>> observe(
        double now_secs, const std::vector<std::pair<std::string, uint64_t>>& totals);

    // Returns stats for all tracked processes at now_secs, sorted by rate_300 desc.
    std::vector<RollingStat> stats(double now_secs) const;

    // Returns processes whose 1-min AND 5-min average rates both exceed
    // threshold_bps and whose observed span is at least min_span_secs.
    std::vector<RollingStat> sustained_over(double now_secs, double threshold_bps, double min_span_secs) const;

private:
    std::map<std::string, uint64_t> prev_totals_;
    // (timestamp_secs, delta_bytes) per process, sorted by timestamp.
    std::map<std::string, std::vector<std::pair<double, uint64_t>>> events_;
};

} // namespace swc::rolling