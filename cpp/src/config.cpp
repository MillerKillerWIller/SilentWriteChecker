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

bool req_u32(const std::string& key, const Json& v, uint32_t& out) {
    (void)key;
    int64_t i = 0;
    if (v.as_i64(i) && i >= 0 && i <= 0xFFFFFFFFLL) {
        out = static_cast<uint32_t>(i);
        return true;
    }
    return false;
}

bool req_bool(const std::string& key, const Json& v, bool& out) {
    (void)key;
    if (v.type == Json::Type::Bool) {
        out = v.bool_value;
        return true;
    }
    return false;
}

bool req_string(const std::string& key, const Json& v, std::string& out) {
    (void)key;
    const std::string* s = v.as_string();
    if (s == nullptr) {
        return false;
    }
    out = *s;
    return true;
}

bool req_string_list(const std::string& key, const Json& v, std::vector<std::string>& out) {
    (void)key;
    if (v.type != Json::Type::Array) {
        return false;
    }
    std::vector<std::string> items;
    items.reserve(v.array_value.size());
    for (const Json& item : v.array_value) {
        const std::string* s = item.as_string();
        if (s == nullptr) {
            return false;
        }
        items.push_back(*s);
    }
    out = std::move(items);
    return true;
}

bool is_hex_color(const std::string& s) {
    if (s.size() != 7 || s[0] != '#') {
        return false;
    }
    for (size_t i = 1; i < s.size(); ++i) {
        char c = s[i];
        bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex) {
            return false;
        }
    }
    return true;
}

} // namespace

Json ui_config_to_json(const UiConfig& ui) {
    Json o = Json::object();
    o.set("theme", Json::string(ui.theme));
    o.set("language", Json::string(ui.language));
    o.set("window_width", Json::integer(static_cast<int64_t>(ui.window_width)));
    o.set("window_height", Json::integer(static_cast<int64_t>(ui.window_height)));
    o.set("start_minimized_to_tray", Json::boolean(ui.start_minimized_to_tray));
    o.set("refresh_interval_secs", Json::integer(static_cast<int64_t>(ui.refresh_interval_secs)));
    o.set("max_rows", Json::integer(static_cast<int64_t>(ui.max_rows)));
    o.set("sort_by", Json::string(ui.sort_by));
    o.set("hide_under_mb", Json::floating(ui.hide_under_mb));
    Json names = Json::array();
    for (const std::string& n : ui.ignore_processes) {
        names.push(Json::string(n));
    }
    o.set("ignore_processes", names);
    o.set("bar_color", Json::string(ui.bar_color));
    o.set("unit_mode", Json::string(ui.unit_mode));
    o.set("autostart", Json::boolean(ui.autostart));
    o.set("alert_cooldown_secs", Json::integer(static_cast<int64_t>(ui.alert_cooldown_secs)));
    o.set("volume_warn_percent", Json::floating(ui.volume_warn_percent));
    return o;
}

bool ui_config_validate(const UiConfig& ui, std::string& err) {
    if (ui.theme != "light" && ui.theme != "dark") {
        err = "config \"ui.theme\" must be \"light\" or \"dark\"";
        return false;
    }
    if (ui.language != "de" && ui.language != "en") {
        err = "config \"ui.language\" must be \"de\" or \"en\"";
        return false;
    }
    if (ui.window_width < 480 || ui.window_width > 10000) {
        err = "config \"ui.window_width\" must be between 480 and 10000";
        return false;
    }
    if (ui.window_height < 360 || ui.window_height > 10000) {
        err = "config \"ui.window_height\" must be between 360 and 10000";
        return false;
    }
    if (ui.refresh_interval_secs < 1 || ui.refresh_interval_secs > 3600) {
        err = "config \"ui.refresh_interval_secs\" must be between 1 and 3600";
        return false;
    }
    if (ui.max_rows < 1 || ui.max_rows > 200) {
        err = "config \"ui.max_rows\" must be between 1 and 200";
        return false;
    }
    if (ui.sort_by != "written_bytes" && ui.sort_by != "life_per_year" && ui.sort_by != "rate_mb_s") {
        err = "config \"ui.sort_by\" must be \"written_bytes\", \"life_per_year\" or \"rate_mb_s\"";
        return false;
    }
    if (!(std::isfinite(ui.hide_under_mb) && ui.hide_under_mb >= 0.0)) {
        err = "config \"ui.hide_under_mb\" must be a finite number >= 0";
        return false;
    }
    if (ui.ignore_processes.size() > 500) {
        err = "config \"ui.ignore_processes\" must contain at most 500 entries";
        return false;
    }
    for (const std::string& n : ui.ignore_processes) {
        // Rust: n.trim().is_empty() -> reject; trim covers spaces/tabs/newlines.
        size_t i = 0;
        size_t j = n.size();
        while (i < j && (n[i] == ' ' || n[i] == '\t' || n[i] == '\n' || n[i] == '\r')) {
            ++i;
        }
        while (j > i && (n[j - 1] == ' ' || n[j - 1] == '\t' || n[j - 1] == '\n' || n[j - 1] == '\r')) {
            --j;
        }
        if (i == j) {
            err = "config \"ui.ignore_processes\" entries must be non-empty strings";
            return false;
        }
    }
    if (!is_hex_color(ui.bar_color)) {
        err = "config \"ui.bar_color\" must be a hex colour like \"#16A37A\"";
        return false;
    }
    if (ui.unit_mode != "decimal" && ui.unit_mode != "binary") {
        err = "config \"ui.unit_mode\" must be \"decimal\" or \"binary\"";
        return false;
    }
    if (ui.alert_cooldown_secs > 86400) {
        err = "config \"ui.alert_cooldown_secs\" must be between 0 and 86400";
        return false;
    }
    if (!(std::isfinite(ui.volume_warn_percent) && ui.volume_warn_percent >= 1.0 && ui.volume_warn_percent <= 100.0)) {
        err = "config \"ui.volume_warn_percent\" must be between 1 and 100";
        return false;
    }
    return true;
}

bool ui_config_from_json(const Json& v, UiConfig& out, std::string& err) {
    if (v.type != Json::Type::Object) {
        err = "config \"ui\" must be an object";
        return false;
    }
    UiConfig ui;
    for (const auto& kv : v.object_value) {
        const std::string& raw_key = kv.first;
        const Json& val = kv.second;
        std::string key = "ui." + raw_key;
        std::string str_val;
        uint32_t u32_val = 0;
        bool bool_val = false;
        double f64_val = 0.0;
        std::vector<std::string> list_val;
        if (raw_key == "theme") {
            if (!req_string(key, val, str_val)) {
                err = "config \"" + key + "\" must be a string";
                return false;
            }
            ui.theme = str_val;
        } else if (raw_key == "language") {
            if (!req_string(key, val, str_val)) {
                err = "config \"" + key + "\" must be a string";
                return false;
            }
            ui.language = str_val;
        } else if (raw_key == "window_width") {
            if (!req_u32(key, val, u32_val)) {
                err = "config \"" + key + "\" must be a non-negative integer";
                return false;
            }
            ui.window_width = u32_val;
        } else if (raw_key == "window_height") {
            if (!req_u32(key, val, u32_val)) {
                err = "config \"" + key + "\" must be a non-negative integer";
                return false;
            }
            ui.window_height = u32_val;
        } else if (raw_key == "start_minimized_to_tray") {
            if (!req_bool(key, val, bool_val)) {
                err = "config \"" + key + "\" must be a boolean";
                return false;
            }
            ui.start_minimized_to_tray = bool_val;
        } else if (raw_key == "refresh_interval_secs") {
            if (!req_u32(key, val, u32_val)) {
                err = "config \"" + key + "\" must be a non-negative integer";
                return false;
            }
            ui.refresh_interval_secs = u32_val;
        } else if (raw_key == "max_rows") {
            if (!req_u32(key, val, u32_val)) {
                err = "config \"" + key + "\" must be a non-negative integer";
                return false;
            }
            ui.max_rows = u32_val;
        } else if (raw_key == "sort_by") {
            if (!req_string(key, val, str_val)) {
                err = "config \"" + key + "\" must be a string";
                return false;
            }
            ui.sort_by = str_val;
        } else if (raw_key == "hide_under_mb") {
            if (!req_f64(key, val, f64_val)) {
                err = "config \"" + key + "\" must be a finite number";
                return false;
            }
            ui.hide_under_mb = f64_val;
        } else if (raw_key == "ignore_processes") {
            if (!req_string_list(key, val, list_val)) {
                err = "config \"" + key + "\" must be an array of strings";
                return false;
            }
            ui.ignore_processes = std::move(list_val);
        } else if (raw_key == "bar_color") {
            if (!req_string(key, val, str_val)) {
                err = "config \"" + key + "\" must be a string";
                return false;
            }
            ui.bar_color = str_val;
        } else if (raw_key == "unit_mode") {
            if (!req_string(key, val, str_val)) {
                err = "config \"" + key + "\" must be a string";
                return false;
            }
            ui.unit_mode = str_val;
        } else if (raw_key == "autostart") {
            if (!req_bool(key, val, bool_val)) {
                err = "config \"" + key + "\" must be a boolean";
                return false;
            }
            ui.autostart = bool_val;
        } else if (raw_key == "alert_cooldown_secs") {
            if (!req_u32(key, val, u32_val)) {
                err = "config \"" + key + "\" must be a non-negative integer";
                return false;
            }
            ui.alert_cooldown_secs = u32_val;
        } else if (raw_key == "volume_warn_percent") {
            if (!req_f64(key, val, f64_val)) {
                err = "config \"" + key + "\" must be a finite number";
                return false;
            }
            ui.volume_warn_percent = f64_val;
        } else {
            err = "unknown config key \"" + key + "\"";
            return false;
        }
    }
    if (!ui_config_validate(ui, err)) {
        return false;
    }
    out = ui;
    return true;
}

namespace {

Json config_base_json(const Config& cfg) {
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

} // namespace

Json config_to_json(const Config& cfg) {
    Json o = config_base_json(cfg);
    o.set("ui", ui_config_to_json(cfg.ui));
    return o;
}

Json config_to_report_json(const Config& cfg) {
    return config_base_json(cfg);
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
    if (!ui_config_validate(cfg.ui, err)) {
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
        } else if (key == "ui") {
            if (!ui_config_from_json(val, cfg.ui, err)) {
                return false;
            }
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

bool write_config(const std::wstring& path, const Config& cfg, std::string& err) {
    std::filesystem::path p(path);
    std::error_code ec;
    std::filesystem::path parent = p.parent_path();
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            err = "cannot create config directory " + temp_path::to_utf8(parent.wstring()) + ": " + ec.message();
            return false;
        }
    }
    if (!write_file(p, config_to_json(cfg).pretty(), err)) {
        err = "cannot write config " + temp_path::to_utf8(path) + ": " + err;
        return false;
    }
    return true;
}

} // namespace swc
