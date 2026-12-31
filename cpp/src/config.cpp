#include "config.hpp"

#include "temp_path.hpp"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace swc {

namespace {

bool req_u64(const std::string& key, const Json& v, uint64_t& out) {
    (void)key;
    int64_t i = 0;
    if (v.as_i64(i) && i >= 0) {
        out = static_cast<uint64_t>(i);
        return true;
    }
    return false;
}

bool req_f64(const std::string& key, const Json& v, double& out) {
    (void)key;
    double d = 0.0;
    if (v.as_f64(d) && std::isfinite(d)) {
        out = d;
        return true;
    }
    return false;
}

} // namespace

Json config_to_json(const Config& cfg) {
    Json o = Json::object();
    o.set("rated_tbw_bytes", Json::integer(static_cast<int64_t>(cfg.rated_tbw_bytes)));
    o.set("daily_volume_alert_bytes", Json::integer(static_cast<int64_t>(cfg.daily_volume_alert_bytes)));
    o.set("process_write_rate_alert_bytes_per_sec", Json::floating(cfg.process_write_rate_alert_bytes_per_sec));
    o.set("temp_warn_c", Json::floating(cfg.temp_warn_c));
    o.set("temp_crit_c", Json::floating(cfg.temp_crit_c));
    o.set("endurance_warn_percent", Json::floating(cfg.endurance_warn_percent));
    o.set("endurance_crit_percent", Json::floating(cfg.endurance_crit_percent));
    o.set("monitor_interval_secs", Json::floating(cfg.monitor_interval_secs));
    o.set("max_processes", Json::integer(static_cast<int64_t>(cfg.max_processes)));
    o.set("report_format", Json::string(cfg.report_format));
    o.set("log_level", Json::string(cfg.log_level));
    return o;
}

bool config_validate(const Config& cfg, std::string& err) {
    if (cfg.rated_tbw_bytes == 0) {
        err = "config \"rated_tbw_bytes\" must be > 0";
        return false;
    }
    if (cfg.daily_volume_alert_bytes == 0) {
        err = "config \"daily_volume_alert_bytes\" must be > 0";
        return false;
    }
    if (!(cfg.process_write_rate_alert_bytes_per_sec > 0.0)) {
        err = "config \"process_write_rate_alert_bytes_per_sec\" must be > 0";
        return false;
    }
    if (!(cfg.temp_warn_c > 0.0 && cfg.temp_warn_c < cfg.temp_crit_c)) {
        err = "config temperatures must satisfy 0 < temp_warn_c < temp_crit_c";
        return false;
    }
    if (!(cfg.endurance_warn_percent > 0.0 && cfg.endurance_warn_percent < cfg.endurance_crit_percent &&
          cfg.endurance_crit_percent <= 200.0)) {
        err = "config endurance thresholds must satisfy 0 < endurance_warn_percent < endurance_crit_percent <= 200";
        return false;
    }
    if (!(cfg.monitor_interval_secs >= 0.2 && cfg.monitor_interval_secs <= 3600.0)) {
        err = "config \"monitor_interval_secs\" must be between 0.2 and 3600";
        return false;
    }
    if (cfg.report_format != "json" && cfg.report_format != "text" && cfg.report_format != "both") {
        err = "config \"report_format\" must be \"json\", \"text\" or \"both\"";
        return false;
    }
    if (cfg.log_level != "debug" && cfg.log_level != "info" && cfg.log_level != "warn" && cfg.log_level != "error") {
        err = "config \"log_level\" must be \"debug\", \"info\", \"warn\" or \"error\"";
        return false;
    }
    return true;
}

bool config_from_json(const Json& root, Config& out, std::string& err) {
    if (root.type != Json::Type::Object) {
        err = "config root must be a JSON object";
        return false;
    }
    Config cfg;
    for (const auto& kv : root.object_value) {
        const std::string& key = kv.first;
        const Json& val = kv.second;
        if (key == "rated_tbw_bytes") {
            if (!req_u64(key, val, cfg.rated_tbw_bytes)) {
                err = "config \"rated_tbw_bytes\" must be a non-negative integer";
                return false;
            }
        } else if (key == "daily_volume_alert_bytes") {
            if (!req_u64(key, val, cfg.daily_volume_alert_bytes)) {
                err = "config \"daily_volume_alert_bytes\" must be a non-negative integer";
                return false;
            }
        } else if (key == "process_write_rate_alert_bytes_per_sec") {
            if (!req_f64(key, val, cfg.process_write_rate_alert_bytes_per_sec)) {
                err = "config \"process_write_rate_alert_bytes_per_sec\" must be a finite number";
                return false;
            }
        } else if (key == "temp_warn_c") {
            if (!req_f64(key, val, cfg.temp_warn_c)) {
                err = "config \"temp_warn_c\" must be a finite number";
                return false;
            }
        } else if (key == "temp_crit_c") {
            if (!req_f64(key, val, cfg.temp_crit_c)) {
                err = "config \"temp_crit_c\" must be a finite number";
                return false;
            }
        } else if (key == "endurance_warn_percent") {
            if (!req_f64(key, val, cfg.endurance_warn_percent)) {
                err = "config \"endurance_warn_percent\" must be a finite number";
                return false;
            }
        } else if (key == "endurance_crit_percent") {
            if (!req_f64(key, val, cfg.endurance_crit_percent)) {
                err = "config \"endurance_crit_percent\" must be a finite number";
                return false;
            }
        } else if (key == "monitor_interval_secs") {
            if (!req_f64(key, val, cfg.monitor_interval_secs)) {
                err = "config \"monitor_interval_secs\" must be a finite number";
                return false;
            }
        } else if (key == "max_processes") {
            uint64_t raw = 0;
            if (!req_u64(key, val, raw)) {
                err = "config \"max_processes\" must be a non-negative integer";
                return false;
            }
            if (raw == 0 || raw > 1000) {
                err = "config \"max_processes\" must be between 1 and 1000";
                return false;
            }
            cfg.max_processes = raw;
        } else if (key == "report_format") {
            const std::string* s = val.as_string();
            if (s == nullptr) {
                err = "config \"report_format\" must be a string";
                return false;
            }
            cfg.report_format = *s;
        } else if (key == "log_level") {
            const std::string* s = val.as_string();
            if (s == nullptr) {
                err = "config \"log_level\" must be a string";
                return false;
            }
            cfg.log_level = *s;
        } else {
            err = "unknown config key \"" + key + "\"";
            return false;
        }
    }
    if (!config_validate(cfg, err)) {
        return false;
    }
    out = cfg;
    return true;
}

namespace {

std::string read_file(const std::filesystem::path& path, bool& ok) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        ok = false;
        return std::string();
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    ok = true;
    return ss.str();
}

bool write_file(const std::filesystem::path& path, const std::string& content, std::string& err) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        err = "cannot write " + temp_path::to_utf8(path.wstring());
        return false;
    }
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    f.flush();
    if (!f) {
        err = "cannot write " + temp_path::to_utf8(path.wstring());
        return false;
    }
    return true;
}

} // namespace

bool config_load_or_create(const std::wstring& path, Config& out, bool& created, std::string& err) {
    std::filesystem::path p(path);
    std::error_code ec;
    bool exists = std::filesystem::exists(p, ec);
    if (ec) {
        err = "cannot read config " + temp_path::to_utf8(path) + ": " + ec.message();
        return false;
    }
    if (exists) {
        bool ok = false;
        std::string text = read_file(p, ok);
        if (!ok) {
            err = "cannot read config " + temp_path::to_utf8(path);
            return false;
        }
        Json root;
        std::string parse_err;
        if (!Json::parse(text, root, parse_err)) {
            err = "config parse error in " + temp_path::to_utf8(path) + ": " + parse_err;
            return false;
        }
        Config cfg;
        if (!config_from_json(root, cfg, parse_err)) {
            err = "config error in " + temp_path::to_utf8(path) + ": " + parse_err;
            return false;
        }
        out = cfg;
        created = false;
        return true;
    }

    Config cfg;
    std::filesystem::path parent = p.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            err = "cannot create config directory " + temp_path::to_utf8(parent.wstring()) + ": " + ec.message();
            return false;
        }
    }
    std::string we;
    if (!write_file(p, config_to_json(cfg).pretty(), we)) {
        err = "cannot write default config " + temp_path::to_utf8(path) + ": " + we;
        return false;
    }
    out = cfg;
    created = true;
    return true;
}

} // namespace swc
