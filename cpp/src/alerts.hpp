// Alert rules: SMART health, temperature, endurance, wear projection,
// session write volume, per-process write rate.
#pragma once

#include "types.hpp"

#include <cstdint>
#include <vector>

namespace swc::alerts {

std::vector<Alert> evaluate_disk(const Config& cfg, const DiskSample& disk, const WearInfo& wear);
std::vector<Alert> evaluate_session(const Config& cfg, uint64_t total_written, const std::vector<ProcRow>& processes,
                                    double interval_secs);

} // namespace swc::alerts
