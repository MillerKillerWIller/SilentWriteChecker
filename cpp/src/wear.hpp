// Wear model (inspired by WearWarden): a 1 TB SSD is rated for 600 TB of
// writes; daily writes project to "percent of rated endurance per year" and
// classify as fine (<1 %/yr), worth_fixing (1-10 %/yr) or urgent (>10 %/yr).
#pragma once

#include "types.hpp"

#include <optional>
#include <string>

namespace swc::wear {

WearInfo not_evaluated(uint64_t rated_tbw_bytes);
double percent_per_year(double day_bytes, uint64_t rated_tbw_bytes);
std::string classify(double percent_per_year);
std::string share_a_year(double p);

// observed_rate_bps is only set when a real measurement interval exists
// (monitor sample 2+); nullopt means "no measured interval yet".
WearInfo evaluate(std::optional<bool> is_ssd, uint64_t rated_tbw_bytes, std::optional<uint64_t> lifetime_writes_bytes,
                  std::optional<double> percentage_used, std::optional<uint64_t> power_on_hours,
                  std::optional<double> observed_rate_bps);

} // namespace swc::wear
