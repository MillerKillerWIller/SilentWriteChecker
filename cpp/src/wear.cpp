#include "wear.hpp"

#include "util.hpp"

#include <cmath>
#include <cstdio>

namespace swc::wear {

WearInfo not_evaluated(uint64_t rated_tbw_bytes) {
    WearInfo info;
    info.rated_tbw_bytes = rated_tbw_bytes;
    info.projection_basis = "none";
    info.share_a_year = "n/a";
    info.wear_class = "unknown";
    return info;
}

double percent_per_year(double day_bytes, uint64_t rated_tbw_bytes) {
    return day_bytes * 365.0 * 100.0 / static_cast<double>(rated_tbw_bytes);
}

std::string classify(double p) {
    if (p < 1.0) {
        return "fine";
    }
    if (p <= 10.0) {
        return "worth_fixing";
    }
    return "urgent";
}

std::string share_a_year(double p) {
    if (!std::isfinite(p) || p < 0.0) {
        return "n/a";
    }
    if (p < 0.1) {
        return "<0.1%";
    }
    if (p < 1.0) {
        // one decimal, floored so values below 1 % never display as 1.0 %
        double floored = std::floor(p * 10.0) / 10.0;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f%%", floored);
        return buf;
    }
    if (p < 100.0) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f%%", p);
        return buf;
    }
    return "over 100%";
}

WearInfo evaluate(std::optional<bool> is_ssd, uint64_t rated_tbw_bytes, std::optional<uint64_t> lifetime_writes_bytes,
                  std::optional<double> percentage_used, std::optional<uint64_t> power_on_hours,
                  std::optional<double> observed_rate_bps) {
    WearInfo info = not_evaluated(rated_tbw_bytes);
    info.lifetime_writes_bytes = lifetime_writes_bytes;
    info.drive_percentage_used = percentage_used;
    if (lifetime_writes_bytes.has_value() && rated_tbw_bytes > 0) {
        info.endurance_used_percent =
            static_cast<double>(*lifetime_writes_bytes) * 100.0 / static_cast<double>(rated_tbw_bytes);
    }
    if (lifetime_writes_bytes.has_value() && power_on_hours.has_value() && *power_on_hours > 0) {
        info.lifetime_avg_bytes_per_day =
            static_cast<double>(*lifetime_writes_bytes) * 24.0 / static_cast<double>(*power_on_hours);
    }

    if (is_ssd.has_value() && !*is_ssd) {
        info.projection_basis = "not_applicable";
        return info;
    }

    std::string basis = "none";
    std::optional<double> projected;
    if (observed_rate_bps.has_value()) {
        basis = "observed_session_rate";
        projected = std::fmax(*observed_rate_bps, 0.0) * 86400.0;
    } else {
        basis = "lifetime_average";
        projected = info.lifetime_avg_bytes_per_day;
    }

    if (projected.has_value()) {
        double p = percent_per_year(*projected, rated_tbw_bytes);
        info.projection_basis = basis;
        info.projected_bytes_per_day = *projected;
        info.percent_per_year = p;
        info.wear_class = classify(p);
        info.share_a_year = share_a_year(p);
    }
    return info;
}

} // namespace swc::wear
