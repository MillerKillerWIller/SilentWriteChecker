// Shared data model for config, collector, wear, alerts and reports.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace swc {

constexpr const char* TOOL_NAME = "SilentWriteChecker";
constexpr const char* VERSION = "1.0.0";
constexpr const char* IMPLEMENTATION = "cpp";
constexpr int SCHEMA_VERSION = 1;

// Optional "ui" block of config.json. Configs written before this block
// existed remain valid: every missing UI key falls back to its default.
struct UiConfig {
    std::string theme = "light"; // "light" | "dark"
    std::string language = "de"; // "de" | "en"
    uint32_t window_width = 920;
    uint32_t window_height = 700;
    bool start_minimized_to_tray = false;
    uint32_t refresh_interval_secs = 5;
    uint32_t max_rows = 15;
    std::string sort_by = "written_bytes"; // "written_bytes" | "life_per_year" | "rate_mb_s"
    double hide_under_mb = 0.0;            // rows below this written size are hidden (0 = show all)
    std::vector<std::string> ignore_processes;
    std::string bar_color = "#16A37A"; // "#RRGGBB"
    std::string unit_mode = "decimal"; // "decimal" (KB/MB/GB) | "binary" (KiB/MiB/GiB)
    bool autostart = false;
    uint32_t alert_cooldown_secs = 300;
    double volume_warn_percent = 90.0;

    // Case-insensitive (ASCII) membership check, matching Rust eq_ignore_ascii_case.
    bool is_ignored(const std::string& name) const {
        for (const std::string& n : ignore_processes) {
            if (n.size() != name.size()) {
                continue;
            }
            bool eq = true;
            for (size_t i = 0; i < n.size(); ++i) {
                char a = n[i];
                char b = name[i];
                if (a >= 'A' && a <= 'Z') {
                    a = static_cast<char>(a - 'A' + 'a');
                }
                if (b >= 'A' && b <= 'Z') {
                    b = static_cast<char>(b - 'A' + 'a');
                }
                if (a != b) {
                    eq = false;
                    break;
                }
            }
            if (eq) {
                return true;
            }
        }
        return false;
    }
};

struct Config {
    uint64_t rated_tbw_bytes = 600000000000000ULL;
    uint64_t daily_volume_alert_bytes = 50000000000ULL;
    double process_write_rate_alert_bytes_per_sec = 50000000.0;
    double temp_warn_c = 70.0;
    double temp_crit_c = 80.0;
    double endurance_warn_percent = 80.0;
    double endurance_crit_percent = 95.0;
    double monitor_interval_secs = 2.0;
    uint64_t max_processes = 15;
    std::string report_format = "both";
    std::string log_level = "info";
    UiConfig ui;
};

struct Alert {
    std::string severity; // "critical" | "warning"
    std::string code;
    std::string message;
};

struct AlertRecord {
    uint32_t sample = 0;
    std::string severity;
    std::string code;
    std::string message;
};

struct AtaAttr {
    uint32_t id = 0;
    std::string name;
    uint32_t value = 0;
    uint32_t worst = 0;
    uint64_t raw = 0;
};

struct SmartInfo {
    std::string source = "unavailable";
    std::string status = "unsupported";
    std::optional<std::string> error;
    std::optional<double> temperature_c;
    std::optional<double> percentage_used;
    std::optional<uint64_t> data_units_written;
    std::optional<uint64_t> lifetime_writes_bytes;
    std::optional<uint64_t> power_on_hours;
    std::optional<uint64_t> power_cycles;
    std::optional<uint64_t> unsafe_shutdowns;
    std::optional<uint64_t> media_errors;
    std::optional<uint32_t> critical_warning;
    // ATA SMART READ DATA checksum (byte 511 = two's complement of bytes
    // 0..=510). nullopt for NVMe and unavailable SMART data.
    std::optional<bool> checksum_valid;
    std::vector<AtaAttr> attrs;

    static SmartInfo unavailable(std::string source, std::string status, std::string error) {
        SmartInfo s;
        s.source = std::move(source);
        s.status = std::move(status);
        s.error = std::move(error);
        return s;
    }
};

struct Telemetry {
    std::string status = "unavailable";
    std::optional<std::string> error;
    uint64_t bytes_read_total = 0;
    uint64_t bytes_written_total = 0;
    uint64_t read_count = 0;
    uint64_t write_count = 0;
    uint64_t bytes_read_delta = 0;
    uint64_t bytes_written_delta = 0;
    double read_bytes_per_sec = 0.0;
    double write_bytes_per_sec = 0.0;
    double elapsed_secs = 0.0;
};

struct WearInfo {
    uint64_t rated_tbw_bytes = 0;
    std::optional<uint64_t> lifetime_writes_bytes;
    std::optional<double> endurance_used_percent;
    std::optional<double> drive_percentage_used;
    std::optional<double> lifetime_avg_bytes_per_day;
    std::string projection_basis = "none";
    std::optional<double> projected_bytes_per_day;
    std::optional<double> percent_per_year;
    std::string share_a_year = "n/a";
    std::string wear_class = "unknown";
};

struct DiskSample {
    uint32_t index = 0;
    std::string model = "Unknown";
    std::string serial;
    std::string firmware;
    std::string bus_type = "Unknown(0)";
    std::optional<bool> is_ssd;
    std::optional<uint64_t> size_bytes;
    SmartInfo smart;
    Telemetry telemetry;
    WearInfo wear;
    std::vector<Alert> alerts;
};

struct VolumeInfo {
    std::string mount;
    std::optional<uint32_t> disk_index;
    uint32_t extents_count = 0;
    uint64_t size_bytes = 0;
    uint64_t free_bytes = 0;
    double used_percent = 0.0;
};

struct ProcRow {
    uint32_t pid = 0;
    std::string name;
    uint64_t read_bytes_total = 0;
    uint64_t write_bytes_total = 0;
    uint64_t bytes_read_delta = 0;
    uint64_t bytes_written_delta = 0;
    double read_bytes_per_sec = 0.0;
    double write_bytes_per_sec = 0.0;
};

struct SampleReport {
    std::string implementation = IMPLEMENTATION;
    std::string version = VERSION;
    double session_started_unix = 0.0;
    std::string timestamp_utc;
    uint32_t sample_index = 0;
    double interval_secs = 0.0;
    std::vector<DiskSample> disks;
    std::vector<VolumeInfo> volumes;
    std::vector<ProcRow> processes;
    uint32_t processes_inaccessible = 0;
    double session_elapsed_secs = 0.0;
    uint64_t session_total_written = 0;
    uint64_t session_total_read = 0;
    double session_avg_write_bps = 0.0;
    uint64_t session_last_interval_written = 0;
    double session_last_interval_secs = 0.0;
    double session_last_interval_write_bps = 0.0;
    std::vector<Alert> session_alerts;
    std::vector<AlertRecord> alert_history;
};

} // namespace swc
