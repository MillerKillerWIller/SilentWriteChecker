#include "alerts.hpp"

#include "util.hpp"

#include <cstdio>

namespace swc::alerts {

namespace {

Alert make_alert(const char* severity, const char* code, std::string message) {
    Alert a;
    a.severity = severity;
    a.code = code;
    a.message = std::move(message);
    return a;
}

} // namespace

std::vector<Alert> evaluate_disk(const Config& cfg, const DiskSample& disk, const WearInfo& wear) {
    std::vector<Alert> out;
    const SmartInfo& s = disk.smart;

    if (s.status == "ok") {
        if (s.critical_warning.has_value() && *s.critical_warning != 0) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "0x%02x", *s.critical_warning);
            out.push_back(make_alert("critical", "SMART_CRITICAL_WARNING",
                                     std::string("NVMe critical warning bits set: ") + buf));
        }
        if (s.temperature_c.has_value()) {
            double t = *s.temperature_c;
            if (t >= cfg.temp_crit_c) {
                out.push_back(make_alert("critical", "SMART_TEMPERATURE_CRITICAL",
                                         "Temperature " + util::fmt2(t) + " C >= critical threshold " +
                                             util::fmt2(cfg.temp_crit_c) + " C"));
            } else if (t >= cfg.temp_warn_c) {
                out.push_back(make_alert("warning", "SMART_TEMPERATURE_WARNING",
                                         "Temperature " + util::fmt2(t) + " C >= warning threshold " +
                                             util::fmt2(cfg.temp_warn_c) + " C"));
            }
        }
        if (s.percentage_used.has_value()) {
            double p = *s.percentage_used;
            if (p >= cfg.endurance_crit_percent) {
                out.push_back(make_alert("critical", "ENDURANCE_NVME_USED_CRITICAL",
                                         "Drive reports " + util::fmt2(p) + " % endurance used (threshold " +
                                             util::fmt2(cfg.endurance_crit_percent) + " %)"));
            } else if (p >= cfg.endurance_warn_percent) {
                out.push_back(make_alert("warning", "ENDURANCE_NVME_USED_WARNING",
                                         "Drive reports " + util::fmt2(p) + " % endurance used (threshold " +
                                             util::fmt2(cfg.endurance_warn_percent) + " %)"));
            }
        }
        if (s.media_errors.has_value() && *s.media_errors > 0) {
            out.push_back(make_alert("warning", "MEDIA_ERRORS",
                                     "NVMe controller reports " + std::to_string(*s.media_errors) + " media errors"));
        }
    }

    if (wear.endurance_used_percent.has_value()) {
        double used = *wear.endurance_used_percent;
        std::string rated_tb = util::fmt0(static_cast<double>(wear.rated_tbw_bytes) / 1e12);
        if (used >= cfg.endurance_crit_percent) {
            out.push_back(make_alert("critical", "ENDURANCE_BUDGET_CRITICAL",
                                     "Lifetime writes use " + util::fmt2(used) + " % of the " + rated_tb +
                                         " TB reference endurance (threshold " +
                                         util::fmt2(cfg.endurance_crit_percent) + " %)"));
        } else if (used >= cfg.endurance_warn_percent) {
            out.push_back(make_alert("warning", "ENDURANCE_BUDGET_WARNING",
                                     "Lifetime writes use " + util::fmt2(used) + " % of the " + rated_tb +
                                         " TB reference endurance (threshold " +
                                         util::fmt2(cfg.endurance_warn_percent) + " %)"));
        }
    }

    if (wear.projection_basis != "none" && wear.projection_basis != "not_applicable") {
        if (wear.percent_per_year.has_value()) {
            std::string msg = "Projected write load " + wear.share_a_year + " (" + wear.projection_basis +
                              ") -> " + util::fmt2(*wear.percent_per_year) + " % of rated endurance per year";
            if (wear.wear_class == "urgent") {
                out.push_back(make_alert("critical", "WEAR_PROJECTION_URGENT", msg));
            } else if (wear.wear_class == "worth_fixing") {
                out.push_back(make_alert("warning", "WEAR_PROJECTION_WORTH_FIXING", msg));
            }
        }
    }
    return out;
}

std::vector<Alert> evaluate_session(const Config& cfg, uint64_t total_written, const std::vector<ProcRow>& processes,
                                    double interval_secs) {
    std::vector<Alert> out;
    if (total_written >= cfg.daily_volume_alert_bytes) {
        out.push_back(make_alert("warning", "SESSION_WRITE_VOLUME_HIGH",
                                 "Session writes " + util::human_bytes(total_written) + " exceed threshold " +
                                     util::human_bytes(cfg.daily_volume_alert_bytes)));
    }
    if (interval_secs > 0.0) {
        for (const auto& p : processes) {
            if (p.write_bytes_per_sec >= cfg.process_write_rate_alert_bytes_per_sec) {
                out.push_back(make_alert("warning", "PROCESS_WRITE_RATE_HIGH",
                                         "Process " + p.name + " (pid " + std::to_string(p.pid) + ") writes at " +
                                             util::human_rate(p.write_bytes_per_sec) + " (threshold " +
                                             util::human_rate(cfg.process_write_rate_alert_bytes_per_sec) + ")"));
            }
        }
    }
    return out;
}

} // namespace swc::alerts
