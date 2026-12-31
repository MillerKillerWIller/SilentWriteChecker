#include "report.hpp"

#include "collector.hpp"
#include "config.hpp"
#include "temp_path.hpp"
#include "util.hpp"
#include "win.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace swc::report {

const char* const LIMITATIONS[7] = {
    "Process I/O counters (GetProcessIoCounters) cover all I/O types (file, device, network), not only disk writes.",
    "Process counters are polled snapshots; very short-lived processes between samples can be missed.",
    "SATA SMART uses ATA pass-through (IOCTL_ATA_PASS_THROUGH) and requires an elevated (administrator) process; otherwise status is privilege_required.",
    "NVMe SMART uses log page 0x02 via IOCTL_STORAGE_QUERY_PROPERTY; availability depends on the storage driver.",
    "Disk telemetry (IOCTL_DISK_PERFORMANCE) counts bytes since boot and resets on reboot.",
    "USB bridges, RAID, virtual and other non-standard controllers may not expose SMART or accurate disk telemetry.",
    "No per-file write tracking (no ETW); lifetime write counters are only available where SMART reports them.",
};

namespace {

Json opt_string(const std::optional<std::string>& v) { return v.has_value() ? Json::string(*v) : Json::null(); }
Json opt_f64(const std::optional<double>& v) { return v.has_value() ? Json::floating(*v) : Json::null(); }
Json opt_u64(const std::optional<uint64_t>& v) {
    return v.has_value() ? Json::integer(static_cast<int64_t>(*v)) : Json::null();
}
Json opt_u32(const std::optional<uint32_t>& v) {
    return v.has_value() ? Json::integer(static_cast<int64_t>(*v)) : Json::null();
}
Json opt_bool(const std::optional<bool>& v) { return v.has_value() ? Json::boolean(*v) : Json::null(); }
Json int_json(uint64_t v) { return Json::integer(static_cast<int64_t>(v)); }

Json smart_json(const SmartInfo& s) {
    Json o = Json::object();
    o.set("source", Json::string(s.source));
    o.set("status", Json::string(s.status));
    o.set("error", opt_string(s.error));
    o.set("temperature_c", opt_f64(s.temperature_c));
    o.set("percentage_used", opt_f64(s.percentage_used));
    o.set("data_units_written", opt_u64(s.data_units_written));
    o.set("lifetime_writes_bytes", opt_u64(s.lifetime_writes_bytes));
    o.set("power_on_hours", opt_u64(s.power_on_hours));
    o.set("power_cycles", opt_u64(s.power_cycles));
    o.set("unsafe_shutdowns", opt_u64(s.unsafe_shutdowns));
    o.set("media_errors", opt_u64(s.media_errors));
    o.set("critical_warning", opt_u32(s.critical_warning));
    o.set("checksum_valid", opt_bool(s.checksum_valid));
    Json attrs = Json::array();
    for (const auto& a : s.attrs) {
        Json ao = Json::object();
        ao.set("id", Json::integer(a.id));
        ao.set("name", Json::string(a.name));
        ao.set("value", Json::integer(a.value));
        ao.set("worst", Json::integer(a.worst));
        ao.set("raw", Json::integer(static_cast<int64_t>(a.raw)));
        attrs.push(std::move(ao));
    }
    o.set("ata_attributes", std::move(attrs));
    return o;
}

Json telemetry_json(const Telemetry& t) {
    Json o = Json::object();
    o.set("status", Json::string(t.status));
    o.set("error", opt_string(t.error));
    o.set("bytes_read_total", int_json(t.bytes_read_total));
    o.set("bytes_written_total", int_json(t.bytes_written_total));
    o.set("read_count", int_json(t.read_count));
    o.set("write_count", int_json(t.write_count));
    o.set("bytes_read_delta", int_json(t.bytes_read_delta));
    o.set("bytes_written_delta", int_json(t.bytes_written_delta));
    o.set("read_bytes_per_sec", Json::floating(t.read_bytes_per_sec));
    o.set("write_bytes_per_sec", Json::floating(t.write_bytes_per_sec));
    o.set("elapsed_secs", Json::floating(t.elapsed_secs));
    return o;
}

Json wear_json(const WearInfo& w) {
    Json o = Json::object();
    o.set("rated_tbw_bytes", int_json(w.rated_tbw_bytes));
    o.set("lifetime_writes_bytes", opt_u64(w.lifetime_writes_bytes));
    o.set("endurance_used_percent", opt_f64(w.endurance_used_percent));
    o.set("drive_percentage_used", opt_f64(w.drive_percentage_used));
    o.set("lifetime_avg_bytes_per_day", opt_f64(w.lifetime_avg_bytes_per_day));
    o.set("projection_basis", Json::string(w.projection_basis));
    o.set("projected_bytes_per_day", opt_f64(w.projected_bytes_per_day));
    o.set("percent_per_year", opt_f64(w.percent_per_year));
    o.set("share_a_year", Json::string(w.share_a_year));
    o.set("class", Json::string(w.wear_class));
    return o;
}

Json alerts_json(const std::vector<Alert>& alerts) {
    Json arr = Json::array();
    for (const auto& a : alerts) {
        Json o = Json::object();
        o.set("severity", Json::string(a.severity));
        o.set("code", Json::string(a.code));
        o.set("message", Json::string(a.message));
        arr.push(std::move(o));
    }
    return arr;
}

Json alert_record_json(const AlertRecord& r) {
    Json o = Json::object();
    o.set("sample", Json::integer(r.sample));
    o.set("severity", Json::string(r.severity));
    o.set("code", Json::string(r.code));
    o.set("message", Json::string(r.message));
    return o;
}

Json disk_json(const DiskSample& d) {
    Json o = Json::object();
    o.set("index", Json::integer(d.index));
    o.set("model", Json::string(d.model));
    o.set("serial", Json::string(d.serial));
    o.set("firmware", Json::string(d.firmware));
    o.set("bus_type", Json::string(d.bus_type));
    o.set("is_ssd", d.is_ssd.has_value() ? Json::boolean(*d.is_ssd) : Json::null());
    o.set("size_bytes", opt_u64(d.size_bytes));
    o.set("smart", smart_json(d.smart));
    o.set("telemetry", telemetry_json(d.telemetry));
    o.set("wear", wear_json(d.wear));
    o.set("alerts", alerts_json(d.alerts));
    return o;
}

Json volume_json(const VolumeInfo& v) {
    Json o = Json::object();
    o.set("mount", Json::string(v.mount));
    o.set("disk_index", opt_u32(v.disk_index));
    o.set("extents_count", Json::integer(v.extents_count));
    o.set("size_bytes", int_json(v.size_bytes));
    o.set("free_bytes", int_json(v.free_bytes));
    o.set("used_percent", Json::floating(v.used_percent));
    return o;
}

Json process_json(const ProcRow& p) {
    Json o = Json::object();
    o.set("pid", Json::integer(p.pid));
    o.set("name", Json::string(p.name));
    o.set("read_bytes_total", int_json(p.read_bytes_total));
    o.set("write_bytes_total", int_json(p.write_bytes_total));
    o.set("bytes_read_delta", int_json(p.bytes_read_delta));
    o.set("bytes_written_delta", int_json(p.bytes_written_delta));
    o.set("read_bytes_per_sec", Json::floating(p.read_bytes_per_sec));
    o.set("write_bytes_per_sec", Json::floating(p.write_bytes_per_sec));
    return o;
}

Json host_json() {
    Json o = Json::object();
    o.set("computer_name", Json::string(win::computer_name()));
    o.set("user", Json::string(win::user_name()));
    o.set("os_version", Json::string(win::os_version_string()));
    o.set("elevated", Json::boolean(win::is_elevated()));
    o.set("process_id", Json::integer(win::current_process_id()));
    return o;
}

const char* yes_no(bool b) { return b ? "yes" : "no"; }

void append(std::string& s, const std::string& part) { s += part; }

} // namespace

Json build_json(const SampleReport& report, const Config& cfg) {
    Json root = Json::object();
    root.set("tool", Json::string(TOOL_NAME));
    root.set("version", Json::string(report.version));
    root.set("implementation", Json::string(report.implementation));
    root.set("schema_version", Json::integer(SCHEMA_VERSION));
    root.set("generated_at_utc", Json::string(report.timestamp_utc));
    root.set("host", host_json());
    root.set("config", config_to_report_json(cfg));
    root.set("temp_dir", Json::string(temp_path::to_utf8(temp_path::temp_root())));

    Json sample = Json::object();
    sample.set("index", Json::integer(report.sample_index));
    sample.set("timestamp_utc", Json::string(report.timestamp_utc));
    sample.set("interval_secs", Json::floating(report.interval_secs));
    root.set("sample", std::move(sample));

    Json disks = Json::array();
    for (const auto& d : report.disks) {
        disks.push(disk_json(d));
    }
    root.set("disks", std::move(disks));

    Json volumes = Json::array();
    for (const auto& v : report.volumes) {
        volumes.push(volume_json(v));
    }
    root.set("volumes", std::move(volumes));

    Json procs = Json::array();
    for (const auto& p : report.processes) {
        procs.push(process_json(p));
    }
    root.set("processes", std::move(procs));

    Json session = Json::object();
    session.set("started_at_utc",
                Json::string(util::format_utc(static_cast<uint64_t>(report.session_started_unix))));
    session.set("elapsed_secs", Json::floating(report.session_elapsed_secs));
    session.set("samples", Json::integer(report.sample_index));
    session.set("total_bytes_written", int_json(report.session_total_written));
    session.set("total_bytes_read", int_json(report.session_total_read));
    session.set("average_write_bytes_per_sec", Json::floating(report.session_avg_write_bps));
    session.set("last_interval_bytes_written", int_json(report.session_last_interval_written));
    session.set("last_interval_secs", Json::floating(report.session_last_interval_secs));
    session.set("last_interval_write_bytes_per_sec", Json::floating(report.session_last_interval_write_bps));
    session.set("alerts", alerts_json(report.session_alerts));
    Json history = Json::array();
    for (const auto& r : report.alert_history) {
        history.push(alert_record_json(r));
    }
    session.set("alert_history", std::move(history));
    root.set("session", std::move(session));

    Json limits = Json::array();
    for (const char* l : LIMITATIONS) {
        limits.push(Json::string(l));
    }
    root.set("limitations", std::move(limits));
    return root;
}

std::string render_text(const SampleReport& report, const Config& cfg) {
    std::string s;
    bool elevated = win::is_elevated();

    append(s, "SilentWriteChecker " + report.version + " (" + report.implementation + ") - report\n");
    append(s, "Generated: " + report.timestamp_utc + " (sample #" + std::to_string(report.sample_index) +
                   ", interval " + util::fmt2(report.interval_secs) + " s)\n");
    append(s, "Host: " + win::computer_name() + "\\" + win::user_name() + " | " + win::os_version_string() +
                   " | elevated: " + yes_no(elevated) + "\n");
    append(s, "Temp dir: " + temp_path::to_utf8(temp_path::temp_root()) + "\n");
    append(s, "Thresholds: rated " + util::fmt0(static_cast<double>(cfg.rated_tbw_bytes) / 1e12) + " TB | daily volume " +
                   util::human_bytes(cfg.daily_volume_alert_bytes) + " | process rate " +
                   util::human_rate(cfg.process_write_rate_alert_bytes_per_sec) + " | temp warn/crit " +
                   util::fmt1(cfg.temp_warn_c) + "/" + util::fmt1(cfg.temp_crit_c) + " C | endurance warn/crit " +
                   util::fmt1(cfg.endurance_warn_percent) + "/" + util::fmt1(cfg.endurance_crit_percent) + " %\n");

    append(s, "\nDISKS (" + std::to_string(report.disks.size()) + ")\n");
    for (const auto& d : report.disks) {
        std::string media = !d.is_ssd.has_value() ? "unknown media" : (*d.is_ssd ? "SSD" : "HDD");
        std::string size = d.size_bytes.has_value() ? util::human_bytes(*d.size_bytes) : "unknown size";
        std::string fw = d.firmware.empty() ? "n/a" : d.firmware;
        std::string sn = d.serial.empty() ? "n/a" : d.serial;
        append(s, "[" + std::to_string(d.index) + "] " + d.model + " | " + d.bus_type + " | " + media + " | " + size +
                       " | FW " + fw + " | SN " + sn + "\n");
        const SmartInfo& sm = d.smart;
        if (sm.status == "ok") {
            append(s, "    SMART : " + sm.source + " | ok");
            if (sm.temperature_c.has_value()) {
                append(s, " | temp " + util::fmt2(*sm.temperature_c) + " C");
            }
            if (sm.percentage_used.has_value()) {
                append(s, " | drive used " + util::fmt2(*sm.percentage_used) + " %");
            }
            if (sm.lifetime_writes_bytes.has_value()) {
                append(s, " | lifetime writes " + util::human_bytes(*sm.lifetime_writes_bytes) + " (" +
                               std::to_string(*sm.lifetime_writes_bytes) + " B)");
            }
            if (sm.power_on_hours.has_value()) {
                append(s, " | power-on " + std::to_string(*sm.power_on_hours) + " h");
            }
            if (sm.power_cycles.has_value()) {
                append(s, " | power cycles " + std::to_string(*sm.power_cycles));
            }
            if (sm.media_errors.has_value()) {
                append(s, " | media errors " + std::to_string(*sm.media_errors));
            }
            if (sm.checksum_valid.has_value()) {
                append(s, *sm.checksum_valid ? " | checksum valid" : " | checksum INVALID (data kept)");
            }
            append(s, "\n");
        } else {
            append(s, "    SMART : " + sm.source + " | " + sm.status +
                           (sm.error.has_value() ? " | " + *sm.error : std::string()) + "\n");
        }
        const Telemetry& t = d.telemetry;
        if (t.status == "ok") {
            append(s, "    WRITE : " + util::human_bytes(t.bytes_written_total) + " total since boot | delta " +
                           util::human_bytes(t.bytes_written_delta) + " | " + util::human_rate(t.write_bytes_per_sec) +
                           " | " + std::to_string(t.write_count) + " writes | " + std::to_string(t.read_count) +
                           " reads\n");
        } else {
            append(s, "    WRITE : telemetry " + t.status +
                           (t.error.has_value() ? " | " + *t.error : std::string()) + "\n");
        }
        const WearInfo& w = d.wear;
        std::string projected = "n/a";
        if (w.projected_bytes_per_day.has_value()) {
            double v = std::fmax(0.0, *w.projected_bytes_per_day);
            projected = util::human_bytes(static_cast<uint64_t>(std::llround(v))) + "/day";
        }
        double ppy = w.percent_per_year.value_or(0.0);
        std::string endurance = w.endurance_used_percent.has_value() ? util::fmt2(*w.endurance_used_percent) + " %"
                                                                     : "n/a";
        append(s, "    WEAR  : class " + w.wear_class + " | share " + w.share_a_year + " | basis " +
                       w.projection_basis + " | projected " + projected + " | " + util::fmt2(ppy) +
                       " %/year | endurance used " + endurance + "\n");
        for (const auto& a : d.alerts) {
            append(s, "    ALERT : [" + a.severity + "] " + a.code + " - " + a.message + "\n");
        }
    }

    append(s, "\nVOLUMES (" + std::to_string(report.volumes.size()) + ")\n");
    for (const auto& v : report.volumes) {
        std::string disk = v.disk_index.has_value() ? std::to_string(*v.disk_index) : "n/a";
        append(s, "  " + v.mount + " -> disk " + disk + " | " + util::human_bytes(v.size_bytes) + " | free " +
                       util::human_bytes(v.free_bytes) + " | used " + util::fmt2(v.used_percent) + " %\n");
    }

    append(s, "\nTOP PROCESSES (" + std::to_string(report.processes.size()) + " listed, " +
                   std::to_string(report.processes_inaccessible) + " inaccessible)\n");
    for (const auto& p : report.processes) {
        append(s, "  " + util::human_rate(p.write_bytes_per_sec) + " | delta " +
                       util::human_bytes(p.bytes_written_delta) + " | total writes " +
                       util::human_bytes(p.write_bytes_total) + " | " + p.name + " (pid " + std::to_string(p.pid) +
                       ")\n");
    }

    append(s, "\nSESSION\n");
    append(s, "  elapsed " + util::fmt2(report.session_elapsed_secs) + " s | samples " +
                   std::to_string(report.sample_index) + " | total written " +
                   util::human_bytes(report.session_total_written) + " | avg " +
                   util::human_rate(report.session_avg_write_bps) + " | last interval " +
                   util::human_bytes(report.session_last_interval_written) + " in " +
                   util::fmt2(report.session_last_interval_secs) + " s (" +
                   util::human_rate(report.session_last_interval_write_bps) + ")\n");
    if (report.session_alerts.empty()) {
        append(s, "  no active session alerts\n");
    } else {
        for (const auto& a : report.session_alerts) {
            append(s, "  ALERT : [" + a.severity + "] " + a.code + " - " + a.message + "\n");
        }
    }
    if (!report.alert_history.empty()) {
        append(s, "  alert history entries: " + std::to_string(report.alert_history.size()) + "\n");
    }

    append(s, "\nLIMITATIONS\n");
    for (const char* l : LIMITATIONS) {
        append(s, std::string("  - ") + l + "\n");
    }
    return s;
}

bool write_reports(const SampleReport& report, const Config& cfg, const std::wstring& out_dir,
                   const std::vector<std::string>& stems, std::vector<std::wstring>& written, std::string& err) {
    std::filesystem::path dir(out_dir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        err = "cannot create report directory " + temp_path::to_utf8(out_dir) + ": " + ec.message();
        return false;
    }
    bool want_json = cfg.report_format == "json" || cfg.report_format == "both";
    bool want_text = cfg.report_format == "text" || cfg.report_format == "both";
    std::string json_text;
    std::string text;
    if (want_json) {
        json_text = build_json(report, cfg).pretty();
    }
    if (want_text) {
        text = render_text(report, cfg);
    }
    written.clear();
    for (const auto& stem : stems) {
        if (want_json) {
            std::filesystem::path path = dir / (stem + ".json");
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            if (!f || !f.write(json_text.data(), static_cast<std::streamsize>(json_text.size()))) {
                err = "cannot write " + temp_path::to_utf8(path.wstring());
                return false;
            }
            f.close();
            if (f.fail()) {
                err = "cannot write " + temp_path::to_utf8(path.wstring());
                return false;
            }
            written.push_back(path.wstring());
        }
        if (want_text) {
            std::filesystem::path path = dir / (stem + ".txt");
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            if (!f || !f.write(text.data(), static_cast<std::streamsize>(text.size()))) {
                err = "cannot write " + temp_path::to_utf8(path.wstring());
                return false;
            }
            f.close();
            if (f.fail()) {
                err = "cannot write " + temp_path::to_utf8(path.wstring());
                return false;
            }
            written.push_back(path.wstring());
        }
    }
    return true;
}

} // namespace swc::report
