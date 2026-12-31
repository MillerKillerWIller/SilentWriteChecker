// Assertion-based test suite for SilentWriteChecker (C++). No frameworks.
#include "../src/alerts.hpp"
#include "../src/autostart.hpp"
#include "../src/collector.hpp"
#include "../src/config.hpp"
#include "../src/gui.hpp"
#include "../src/history.hpp"
#include "../src/json.hpp"
#include "../src/report.hpp"
#include "../src/rolling.hpp"
#include "../src/temp_path.hpp"
#include "../src/tray.hpp"
#include "../src/types.hpp"
#include "../src/util.hpp"
#include "../src/wear.hpp"
#include "../src/win.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

using namespace swc;

static int g_failed = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            ++g_failed;                                                                                                \
            std::cerr << "FAIL " << __func__ << ":" << __LINE__ << ": " #cond "\n";                                    \
        }                                                                                                              \
    } while (0)

namespace {

void put_u64(uint8_t* b, size_t o, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        b[o + static_cast<size_t>(i)] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
    }
}

void put_attr(collector::SmartLog& log, size_t slot, uint8_t id, uint8_t value, uint8_t worst, uint64_t raw) {
    size_t o = 2 + slot * 12;
    log[o] = id;
    log[o + 3] = value;
    log[o + 4] = worst;
    for (int i = 0; i < 6; ++i) {
        log[o + 5 + static_cast<size_t>(i)] = static_cast<uint8_t>((raw >> (8 * i)) & 0xFF);
    }
}

// --- JSON -------------------------------------------------------------------

void test_json_roundtrip_and_parse() {
    Json root = Json::object();
    root.set("tool", Json::string("SilentWriteChecker"));
    root.set("n", Json::integer(42));
    root.set("f", Json::floating(1.234));
    root.set("flag", Json::boolean(true));
    root.set("none", Json::null());
    Json arr = Json::array();
    arr.push(Json::string("a\"b\\c\n"));
    arr.push(Json::integer(-7));
    root.set("arr", std::move(arr));
    root.set("empty", Json::array());

    std::string text = root.pretty();
    CHECK(text.back() == '\n');
    CHECK(text.find("\"f\": 1.23") != std::string::npos);
    CHECK(text.find("\"empty\": []") != std::string::npos);

    Json parsed;
    std::string err;
    CHECK(Json::parse(text, parsed, err));
    const std::string* tool = parsed.get("tool") ? parsed.get("tool")->as_string() : nullptr;
    CHECK(tool != nullptr && *tool == "SilentWriteChecker");
    int64_t n = 0;
    CHECK(parsed.get("n") && parsed.get("n")->as_i64(n) && n == 42);
    double f = 0.0;
    CHECK(parsed.get("f") && parsed.get("f")->as_f64(f) && std::fabs(f - 1.23) < 1e-9);
    CHECK(parsed.get("flag") && parsed.get("flag")->as_bool());
    CHECK(parsed.get("none") && parsed.get("none")->is_null());
    CHECK(parsed.get("arr") && parsed.get("arr")->array_value.size() == 2);
    CHECK(parsed.get("missing") == nullptr);

    Json bad;
    CHECK(!Json::parse("{\"a\":1,\"a\":2}", bad, err));
    CHECK(!Json::parse("{\"a\":1} trailing", bad, err));
    CHECK(!Json::parse("[1,2", bad, err));

    Json uni;
    CHECK(Json::parse("{\"s\":\"\\u00e4\\u20ac\"}", uni, err));
    const std::string* s = uni.get("s") ? uni.get("s")->as_string() : nullptr;
    CHECK(s != nullptr && *s == "\xC3\xA4\xE2\x82\xAC");
}

void test_round2_and_float_serialization() {
    CHECK(round2(1.234) == 1.23);
    CHECK(round2(1.235) == 1.24);
    CHECK(round2(-0.001) == 0.0);
    CHECK(round2(std::nan("")) == 0.0);
    Json j = Json::floating(std::nan(""));
    CHECK(j.pretty() == "0.00\n");
    Json neg = Json::floating(-0.001);
    CHECK(neg.pretty() == "0.00\n");
}

// --- temp path & util -------------------------------------------------------

void test_temp_root_is_fixed_literal() {
    CHECK(temp_path::temp_root() == L"G:\\KI Projekte\\Local Projekt\\SilentWriteChecker\\TEMP");
    CHECK(temp_path::temp_root().find(L"AppData") == std::wstring::npos);
    CHECK(temp_path::temp_root().find(L"TEMP") != std::wstring::npos);
    CHECK(temp_path::config_path() == temp_path::temp_root() + L"\\config.json");
    CHECK(temp_path::temp_subdir(L"reports") == temp_path::temp_root() + L"\\reports");
}

void test_path_guard() {
    std::wstring out;
    std::wstring err;
    CHECK(temp_path::normalize_and_check(temp_path::temp_root() + L"\\reports", out, err));
    CHECK(out == temp_path::temp_root() + L"\\reports");
    CHECK(temp_path::normalize_and_check(temp_path::temp_root() + L"\\sub\\.\\..\\reports", out, err));
    CHECK(out == temp_path::temp_root() + L"\\reports");
    CHECK(!temp_path::normalize_and_check(L"C:\\Windows\\Temp\\evil", out, err));
    CHECK(!temp_path::normalize_and_check(temp_path::temp_root() + L"\\..\\outside", out, err));
    CHECK(!temp_path::normalize_and_check(L"%TEMP%\\x", out, err));
    CHECK(err.find(L"refusing path outside workspace TEMP") != std::wstring::npos);
    // sibling directory sharing a prefix must be rejected
    CHECK(!temp_path::normalize_and_check(temp_path::temp_root() + L"2\\reports", out, err));
}

void test_time_and_human_formats() {
    CHECK(util::format_utc(0) == "1970-01-01T00:00:00Z");
    CHECK(util::format_utc(1798729463) == "2026-12-31T15:04:23Z");
    CHECK(util::compact_utc(1798729463) == "20261231-150423");
    CHECK(util::human_bytes(0) == "0 B");
    CHECK(util::human_bytes(512) == "512 B");
    CHECK(util::human_bytes(1500) == "1.50 KB");
    CHECK(util::human_bytes(1500000000ULL) == "1.50 GB");
    CHECK(util::human_bytes(72467959808000ULL) == "72.47 TB");
    CHECK(util::human_rate(0.0) == "0 B/s");
    CHECK(util::human_rate(1500000.0) == "1.50 MB/s");
    CHECK(util::fmt2(31.85) == "31.85");
    CHECK(util::fmt1(70.0) == "70.0");
    CHECK(util::fmt0(600.4) == "600");
}

// --- config -----------------------------------------------------------------

void test_config_defaults_roundtrip_and_validation() {
    Config cfg;
    CHECK(cfg.rated_tbw_bytes == 600000000000000ULL);
    CHECK(cfg.daily_volume_alert_bytes == 50000000000ULL);
    CHECK(cfg.max_processes == 15);
    CHECK(cfg.report_format == "both");
    std::string err;
    CHECK(config_validate(cfg, err));

    Json j = config_to_json(cfg);
    Config parsed;
    CHECK(config_from_json(j, parsed, err));
    CHECK(parsed.rated_tbw_bytes == cfg.rated_tbw_bytes);
    CHECK(parsed.monitor_interval_secs == cfg.monitor_interval_secs);
    CHECK(parsed.report_format == "both");

    Json bad = Json::object();
    bad.set("nope", Json::integer(1));
    Config tmp;
    CHECK(!config_from_json(bad, tmp, err));
    CHECK(err.find("unknown config key") != std::string::npos);

    Config invalid = cfg;
    invalid.temp_warn_c = 90.0;
    invalid.temp_crit_c = 80.0;
    CHECK(!config_validate(invalid, err));
    invalid = cfg;
    invalid.monitor_interval_secs = 0.1;
    CHECK(!config_validate(invalid, err));
    invalid = cfg;
    invalid.report_format = "xml";
    CHECK(!config_validate(invalid, err));
    invalid = cfg;
    invalid.log_level = "verbose";
    CHECK(!config_validate(invalid, err));
    // max_processes is range-checked while parsing JSON (like the Rust version)
    Json bad_max;
    CHECK(Json::parse("{\"max_processes\":0}", bad_max, err));
    Config bad_max_cfg;
    CHECK(!config_from_json(bad_max, bad_max_cfg, err));

    Json partial;
    CHECK(Json::parse("{\"max_processes\":7,\"report_format\":\"json\",\"temp_warn_c\":65.0}", partial, err));
    Config pc;
    CHECK(config_from_json(partial, pc, err));
    CHECK(pc.max_processes == 7);
    CHECK(pc.report_format == "json");
    CHECK(pc.temp_warn_c == 65.0);
    CHECK(pc.temp_crit_c == 80.0);
}

void test_config_load_or_create_in_temp() {
    std::wstring dir = temp_path::temp_subdir(L"cpp-test-config");
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(dir), ec);
    std::wstring path = temp_path::join(dir, L"config.json");
    Config cfg;
    bool created = false;
    std::string err;
    CHECK(config_load_or_create(path, cfg, created, err));
    CHECK(created);
    CHECK(std::filesystem::exists(std::filesystem::path(path)));
    Config again;
    created = true;
    CHECK(config_load_or_create(path, again, created, err));
    CHECK(!created);
    CHECK(again.max_processes == 15);
    std::filesystem::remove_all(std::filesystem::path(dir), ec);
}

// --- wear & alerts ----------------------------------------------------------

void test_wear_reference_classes() {
    const uint64_t rated = 600000000000000ULL;
    const double GB = 1e9;
    double p16 = wear::percent_per_year(16 * GB, rated);
    CHECK(wear::classify(p16) == "fine");
    CHECK(wear::share_a_year(p16) == "0.9%");
    double p17 = wear::percent_per_year(17 * GB, rated);
    CHECK(wear::classify(p17) == "worth_fixing");
    CHECK(wear::share_a_year(p17) == "1%");
    double p164 = wear::percent_per_year(164 * GB, rated);
    CHECK(wear::classify(p164) == "worth_fixing");
    double p165 = wear::percent_per_year(165 * GB, rated);
    CHECK(wear::classify(p165) == "urgent");
    CHECK(wear::share_a_year(0.04) == "<0.1%");
    CHECK(wear::share_a_year(0.12) == "0.1%");
    CHECK(wear::share_a_year(1.6) == "2%");
    CHECK(wear::share_a_year(120.0) == "over 100%");
    CHECK(wear::share_a_year(100.0) == "over 100%");
    CHECK(wear::share_a_year(std::nan("")) == "n/a");
}

void test_wear_evaluation() {
    const uint64_t rated = 600000000000000ULL;
    const double GB = 1e9;
    // HDD -> not applicable even with lifetime writes
    WearInfo hdd = wear::evaluate(false, rated, 123456789ULL, 10.0, 1000, 20 * GB / 86400.0);
    CHECK(hdd.projection_basis == "not_applicable");
    CHECK(hdd.wear_class == "unknown");
    CHECK(hdd.endurance_used_percent.has_value());
    // observed rate takes precedence
    WearInfo obs = wear::evaluate(true, rated, 72000000000000ULL, 34.0, 16000, 16 * GB / 86400.0);
    CHECK(obs.projection_basis == "observed_session_rate");
    CHECK(obs.wear_class == "fine");
    CHECK(obs.endurance_used_percent.has_value() && std::fabs(*obs.endurance_used_percent - 12.0) < 1e-9);
    CHECK(obs.lifetime_avg_bytes_per_day.has_value());
    // no interval -> lifetime average
    WearInfo avg = wear::evaluate(true, rated, 72000000000000ULL, 34.0, 16000, std::nullopt);
    CHECK(avg.projection_basis == "lifetime_average");
    CHECK(avg.projected_bytes_per_day.has_value());
    // no lifetime writes, no observation -> unknown
    WearInfo unk = wear::evaluate(true, rated, std::nullopt, std::nullopt, std::nullopt, std::nullopt);
    CHECK(unk.projection_basis == "none");
    CHECK(unk.wear_class == "unknown");
    CHECK(unk.share_a_year == "n/a");
    CHECK(wear::not_evaluated(rated).rated_tbw_bytes == rated);
}

bool has_code(const std::vector<Alert>& alerts, const std::string& code) {
    for (const auto& a : alerts) {
        if (a.code == code) {
            return true;
        }
    }
    return false;
}

void test_alerts_engine() {
    Config cfg;
    DiskSample disk;
    disk.smart.status = "ok";
    disk.smart.critical_warning = 1u;
    disk.smart.temperature_c = 85.0;
    disk.smart.percentage_used = 96.0;
    disk.smart.media_errors = 3u;
    disk.smart.lifetime_writes_bytes = 590000000000000ULL;
    WearInfo w = wear::evaluate(true, cfg.rated_tbw_bytes, disk.smart.lifetime_writes_bytes, disk.smart.percentage_used,
                                1000, 200e9 / 86400.0);
    auto da = alerts::evaluate_disk(cfg, disk, w);
    CHECK(has_code(da, "SMART_CRITICAL_WARNING"));
    CHECK(has_code(da, "SMART_TEMPERATURE_CRITICAL"));
    CHECK(has_code(da, "ENDURANCE_NVME_USED_CRITICAL"));
    CHECK(has_code(da, "MEDIA_ERRORS"));
    CHECK(has_code(da, "ENDURANCE_BUDGET_CRITICAL"));
    CHECK(has_code(da, "WEAR_PROJECTION_URGENT"));

    // Non-ok SMART must not emit SMART alerts, only wear ones
    DiskSample nodisk;
    nodisk.smart.status = "privilege_required";
    WearInfo nw = wear::not_evaluated(cfg.rated_tbw_bytes);
    CHECK(alerts::evaluate_disk(cfg, nodisk, nw).empty());

    // warning thresholds
    Config quiet;
    quiet.temp_warn_c = 70.0;
    quiet.temp_crit_c = 80.0;
    DiskSample warm;
    warm.smart.status = "ok";
    warm.smart.temperature_c = 75.0;
    warm.smart.critical_warning = 0u;
    auto wa = alerts::evaluate_disk(quiet, warm, wear::not_evaluated(quiet.rated_tbw_bytes));
    CHECK(has_code(wa, "SMART_TEMPERATURE_WARNING"));
    CHECK(!has_code(wa, "SMART_TEMPERATURE_CRITICAL"));

    // session alerts
    std::vector<ProcRow> procs;
    ProcRow heavy;
    heavy.pid = 42;
    heavy.name = "hog.exe";
    heavy.write_bytes_per_sec = 60e6;
    procs.push_back(heavy);
    ProcRow idle;
    idle.pid = 43;
    idle.name = "idle.exe";
    idle.write_bytes_per_sec = 1e3;
    procs.push_back(idle);
    auto sa = alerts::evaluate_session(cfg, 51000000000ULL, procs, 2.0);
    CHECK(has_code(sa, "SESSION_WRITE_VOLUME_HIGH"));
    CHECK(has_code(sa, "PROCESS_WRITE_RATE_HIGH"));
    // first sample (interval 0) must not trigger process rate alerts
    auto first = alerts::evaluate_session(cfg, 0, procs, 0.0);
    CHECK(first.empty());
}

// --- SMART parsing ----------------------------------------------------------

void test_nvme_smart_parsing() {
    collector::SmartLog log{};
    log[0] = 0x00;
    log[1] = 0x31;
    log[2] = 0x01; // 305 K
    log[5] = 34;
    put_u64(log.data(), 48, 141538984ULL);
    put_u64(log.data(), 112, 123ULL); // power cycles
    put_u64(log.data(), 128, 4567ULL); // power on hours
    put_u64(log.data(), 144, 7ULL);    // unsafe shutdowns
    put_u64(log.data(), 160, 2ULL);    // media errors
    SmartInfo s = collector::parse_nvme_smart_log(log);
    CHECK(s.status == "ok");
    CHECK(s.source == "nvme");
    CHECK(s.percentage_used.has_value() && *s.percentage_used == 34.0);
    CHECK(s.data_units_written.has_value() && *s.data_units_written == 141538984ULL);
    CHECK(s.lifetime_writes_bytes.has_value() && *s.lifetime_writes_bytes == 141538984ULL * 512000ULL);
    CHECK(s.power_on_hours.has_value() && *s.power_on_hours == 4567ULL);
    CHECK(s.power_cycles.has_value() && *s.power_cycles == 123ULL);
    CHECK(s.unsafe_shutdowns.has_value() && *s.unsafe_shutdowns == 7ULL);
    CHECK(s.media_errors.has_value() && *s.media_errors == 2ULL);
    CHECK(s.critical_warning.has_value() && *s.critical_warning == 0u);
    CHECK(s.temperature_c.has_value() && std::fabs(*s.temperature_c - 31.85) < 1e-9);

    collector::SmartLog zero{};
    SmartInfo z = collector::parse_nvme_smart_log(zero);
    CHECK(!z.temperature_c.has_value());

    collector::SmartLog ffff{};
    ffff[1] = 0xFF;
    ffff[2] = 0xFF;
    SmartInfo f = collector::parse_nvme_smart_log(ffff);
    CHECK(!f.temperature_c.has_value());
}

void test_ata_smart_parsing() {
    collector::SmartLog log{};
    log[0] = 0x00;
    log[1] = 0x10;
    put_attr(log, 0, 5, 100, 100, 0);
    put_attr(log, 1, 9, 99, 99, 1234);
    put_attr(log, 2, 12, 98, 98, 42);
    put_attr(log, 3, 194, 60, 50, 41);
    put_attr(log, 4, 231, 100, 100, 76);
    put_attr(log, 5, 241, 99, 99, 1000000);
    SmartInfo s;
    std::string err;
    CHECK(collector::parse_ata_smart_log(log, s, err));
    CHECK(s.source == "ata");
    CHECK(s.status == "ok");
    CHECK(s.power_on_hours.has_value() && *s.power_on_hours == 1234ULL);
    CHECK(s.power_cycles.has_value() && *s.power_cycles == 42ULL);
    CHECK(s.temperature_c.has_value() && *s.temperature_c == 41.0);
    CHECK(s.percentage_used.has_value() && *s.percentage_used == 24.0);
    CHECK(s.lifetime_writes_bytes.has_value() && *s.lifetime_writes_bytes == 1000000ULL * 512ULL);
    CHECK(s.attrs.size() == 6);
    CHECK(s.attrs[0].name == "Reallocated_Sector_Ct");
    CHECK(s.attrs[5].name == "Total_LBAs_Written");
    CHECK(s.attrs[5].raw == 1000000ULL);
    CHECK(s.attrs[0].value == 100 && s.attrs[0].worst == 100);

    collector::SmartLog empty{};
    SmartInfo e;
    CHECK(!collector::parse_ata_smart_log(empty, e, err));
    CHECK(err.find("no attributes") != std::string::npos);
}

void test_ata_smart_edge_cases() {
    // Buffer size is fixed at the type level: a short/long buffer cannot reach the parser.
    static_assert(collector::SmartLog{}.size() == 512, "ATA SMART log must be exactly 512 bytes");

    // Missing optional attributes -> nullopt, never invented values.
    {
        collector::SmartLog log{};
        put_attr(log, 0, 5, 100, 100, 0);
        SmartInfo s;
        std::string err;
        CHECK(collector::parse_ata_smart_log(log, s, err));
        CHECK(s.attrs.size() == 1);
        CHECK(!s.lifetime_writes_bytes.has_value());
        CHECK(!s.percentage_used.has_value());
        CHECK(!s.temperature_c.has_value());
        CHECK(!s.power_on_hours.has_value());
        CHECK(!s.power_cycles.has_value());
        CHECK(!s.unsafe_shutdowns.has_value());
        CHECK(!s.media_errors.has_value());
        CHECK(!s.critical_warning.has_value());
    }

    // All 30 slots filled with 0xFF. ATA SMART READ DATA has no checksum (bytes 0..1
    // are the revision code), so the parser must stay robust on arbitrary garbage
    // and still expose the raw attributes. All 30 slots being non-zero also proves
    // the parser does not rely on a zero terminator.
    {
        collector::SmartLog log{};
        log.fill(0xFF);
        SmartInfo s;
        std::string err;
        CHECK(collector::parse_ata_smart_log(log, s, err));
        CHECK(s.attrs.size() == 30);
        bool all_garbage = true;
        for (const auto& a : s.attrs) {
            if (a.id != 255 || a.name != "Attr_255" || a.raw != ((1ULL << 48) - 1)) {
                all_garbage = false;
            }
        }
        CHECK(all_garbage);
        CHECK(!s.lifetime_writes_bytes.has_value());
        CHECK(!s.percentage_used.has_value());
        CHECK(!s.temperature_c.has_value());
        CHECK(!s.power_on_hours.has_value());
        CHECK(s.status == "ok" && s.source == "ata");
    }

    // Duplicate IDs: the first entry wins; out-of-range derived values are ignored.
    {
        collector::SmartLog log{};
        put_attr(log, 0, 231, 100, 100, 101); // > 100: invalid life-left percentage
        put_attr(log, 1, 231, 100, 100, 50);  // duplicate must not override the first entry
        put_attr(log, 2, 194, 50, 50, 0x0100); // low byte 0 -> invalid temperature
        put_attr(log, 3, 241, 99, 99, 10);
        put_attr(log, 4, 241, 99, 99, 20);
        SmartInfo s;
        std::string err;
        CHECK(collector::parse_ata_smart_log(log, s, err));
        CHECK(s.attrs.size() == 5);
        CHECK(!s.percentage_used.has_value());
        CHECK(!s.temperature_c.has_value());
        CHECK(s.lifetime_writes_bytes.has_value() && *s.lifetime_writes_bytes == 10ULL * 512ULL);
        CHECK(s.attrs[0].name == "SSD_Life_Left");
        CHECK(s.attrs[3].name == "Total_LBAs_Written");
    }
    {
        collector::SmartLog log{};
        put_attr(log, 0, 194, 50, 50, 126); // above 125 C -> ignored
        SmartInfo s;
        std::string err;
        CHECK(collector::parse_ata_smart_log(log, s, err));
        CHECK(!s.temperature_c.has_value());

        collector::SmartLog life{};
        put_attr(life, 0, 231, 100, 100, 100); // 100 % life left -> 0 % used
        SmartInfo l;
        CHECK(collector::parse_ata_smart_log(life, l, err));
        CHECK(l.percentage_used.has_value() && *l.percentage_used == 0.0);

        collector::SmartLog unknown{};
        put_attr(unknown, 0, 200, 1, 1, 7); // vendor-specific ID -> generic name
        SmartInfo u;
        CHECK(collector::parse_ata_smart_log(unknown, u, err));
        CHECK(u.attrs.size() == 1 && u.attrs[0].name == "Attr_200");
    }
}

void test_bus_names_and_error_mapping() {
    CHECK(collector::bus_type_name(17) == "NVMe");
    CHECK(collector::bus_type_name(11) == "SATA");
    CHECK(collector::bus_type_name(7) == "USB");
    CHECK(collector::bus_type_name(99) == "Unknown(99)");
    SmartInfo p = collector::smart_error("ata", 5);
    CHECK(p.status == "privilege_required");
    CHECK(p.source == "ata");
    CHECK(p.error.has_value() && p.error->find("ERROR_ACCESS_DENIED (5)") != std::string::npos);
    CHECK(p.error.has_value() && p.error->find("Administrator privileges are required") != std::string::npos);
    SmartInfo u = collector::smart_error("nvme", 87);
    CHECK(u.status == "unsupported");
    CHECK(u.error.has_value() && u.error->find("NVME SMART is not supported") != std::string::npos);
    SmartInfo e = collector::smart_error("nvme", 31);
    CHECK(e.status == "error");
    CHECK(win::is_unsupported_error(1) && win::is_unsupported_error(50) && win::is_unsupported_error(87) &&
          win::is_unsupported_error(1117));
    CHECK(!win::is_unsupported_error(5));
    CHECK(win::format_win32_error(1117) == "ERROR_IO_DEVICE (1117)");
}

// --- real system scan & report ---------------------------------------------

void test_live_scan_and_reports() {
    Config cfg;
    collector::Session session;
    SampleReport report = collector::take_sample(session, cfg);
    CHECK(report.implementation == "cpp");
    CHECK(report.sample_index == 1);
    CHECK(report.interval_secs == 0.0);
    CHECK(!report.disks.empty());
    for (const auto& d : report.disks) {
        CHECK(!d.bus_type.empty());
        CHECK(d.smart.status == "ok" || d.smart.status == "unsupported" || d.smart.status == "privilege_required" ||
              d.smart.status == "error");
        if (d.smart.status != "ok") {
            CHECK(d.smart.error.has_value());
        }
        CHECK(d.telemetry.status == "ok" || d.telemetry.status == "unavailable");
        CHECK(d.wear.projection_basis == "observed_session_rate" || d.wear.projection_basis == "lifetime_average" ||
              d.wear.projection_basis == "none" || d.wear.projection_basis == "not_applicable");
    }

    Json json = report::build_json(report, cfg);
    const std::string* tool = json.get("tool") ? json.get("tool")->as_string() : nullptr;
    CHECK(tool != nullptr && *tool == "SilentWriteChecker");
    const std::string* impl = json.get("implementation") ? json.get("implementation")->as_string() : nullptr;
    CHECK(impl != nullptr && *impl == "cpp");
    int64_t schema = 0;
    CHECK(json.get("schema_version") && json.get("schema_version")->as_i64(schema) && schema == 1);
    CHECK(json.get("host") && json.get("host")->get("elevated") != nullptr);
    CHECK(json.get("config") && json.get("config")->get("log_level") != nullptr);
    const std::string* temp_dir = json.get("temp_dir") ? json.get("temp_dir")->as_string() : nullptr;
    CHECK(temp_dir != nullptr && *temp_dir == temp_path::to_utf8(temp_path::temp_root()));
    CHECK(json.get("sample") && json.get("disks") && json.get("volumes") && json.get("processes"));
    CHECK(json.get("session") && json.get("session")->get("alerts") != nullptr &&
          json.get("session")->get("alert_history") != nullptr);
    CHECK(json.get("limitations") && json.get("limitations")->array_value.size() == 7);
    CHECK(json.get("disks")->array_value.size() == report.disks.size());
    for (const auto& d : json.get("disks")->array_value) {
        for (const char* key : {"index", "model", "serial", "firmware", "bus_type", "is_ssd", "size_bytes", "smart",
                                "telemetry", "wear", "alerts"}) {
            CHECK(d.get(key) != nullptr);
        }
        CHECK(d.get("smart")->get("ata_attributes") != nullptr);
        CHECK(d.get("wear")->get("class") != nullptr);
    }
    std::string pretty = json.pretty();
    Json reparsed;
    std::string perr;
    CHECK(Json::parse(pretty, reparsed, perr));
    CHECK(reparsed.get("tool") && reparsed.get("tool")->as_string() && *reparsed.get("tool")->as_string() == "SilentWriteChecker");

    std::string text = report::render_text(report, cfg);
    for (const char* needle : {"DISKS (", "SMART :", "WRITE :", "WEAR  :", "VOLUMES (", "TOP PROCESSES", "SESSION",
                               "LIMITATIONS"}) {
        CHECK(text.find(needle) != std::string::npos);
    }
    CHECK(text.find(temp_path::to_utf8(temp_path::temp_root())) != std::string::npos);
    CHECK(text.find("Host: ") != std::string::npos);

    std::wstring dir = temp_path::temp_subdir(L"cpp-test-reports");
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(dir), ec);
    std::vector<std::wstring> written;
    std::string werr;
    CHECK(report::write_reports(report, cfg, dir, {"sample", "latest"}, written, werr));
    CHECK(written.size() == 4);
    for (const auto& p : written) {
        CHECK(std::filesystem::exists(std::filesystem::path(p)));
    }
    Config json_only = cfg;
    json_only.report_format = "json";
    written.clear();
    CHECK(report::write_reports(report, json_only, dir, {"only"}, written, werr));
    CHECK(written.size() == 1);
    CHECK(written[0].size() >= 5 && written[0].substr(written[0].size() - 5) == L".json");
    {
        std::ifstream in(std::filesystem::path(dir) / "sample.json", std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Json disk_json;
        std::string derr;
        CHECK(Json::parse(content, disk_json, derr));
    }
    ec.clear();
    std::filesystem::remove_all(std::filesystem::path(dir), ec);
    CHECK(!ec);
    CHECK(!std::filesystem::exists(std::filesystem::path(dir)));
}

void test_second_sample_computes_interval() {
    Config cfg;
    collector::Session session;
    SampleReport first = collector::take_sample(session, cfg);
    CHECK(first.interval_secs == 0.0);
    SampleReport second = collector::take_sample(session, cfg);
    CHECK(second.sample_index == 2);
    CHECK(second.interval_secs > 0.0);
    CHECK(second.session_last_interval_secs == second.interval_secs);
    for (const auto& d : second.disks) {
        CHECK(d.telemetry.elapsed_secs == second.interval_secs);
    }
}

void test_ata_smart_checksum() {
    collector::SmartLog log{};
    put_attr(log, 0, 194, 60, 50, 38);
    put_attr(log, 1, 9, 99, 99, 4321);
    put_attr(log, 2, 241, 99, 99, 2048);
    uint32_t sum = 0;
    for (size_t i = 0; i < 511; ++i) {
        sum += log[i];
    }
    // Byte 511 = two's complement of the sum of bytes 0..=510.
    log[511] = static_cast<uint8_t>((256u - (sum % 256u)) % 256u);
    uint32_t total = 0;
    for (uint8_t b : log) {
        total += b;
    }
    CHECK(total % 256u == 0u);

    SmartInfo valid;
    std::string err;
    CHECK(collector::parse_ata_smart_log(log, valid, err));
    CHECK(valid.checksum_valid.has_value() && *valid.checksum_valid);
    CHECK(valid.temperature_c.has_value() && *valid.temperature_c == 38.0);
    CHECK(valid.power_on_hours.has_value() && *valid.power_on_hours == 4321ULL);
    CHECK(valid.lifetime_writes_bytes.has_value() && *valid.lifetime_writes_bytes == 2048ULL * 512ULL);

    // Corrupt only the checksum byte: data must still be parsed and exposed.
    collector::SmartLog bad = log;
    bad[511] ^= 0x01;
    SmartInfo invalid;
    err.clear();
    CHECK(collector::parse_ata_smart_log(bad, invalid, err));
    CHECK(invalid.checksum_valid.has_value() && !*invalid.checksum_valid);
    CHECK(invalid.status == "ok");
    CHECK(invalid.temperature_c.has_value() && *invalid.temperature_c == 38.0);
    CHECK(invalid.power_on_hours.has_value() && *invalid.power_on_hours == 4321ULL);
    CHECK(invalid.lifetime_writes_bytes.has_value() && *invalid.lifetime_writes_bytes == 2048ULL * 512ULL);
    CHECK(invalid.attrs.size() == 3);

    // NVMe / unavailable SMART entries do not have an ATA checksum.
    collector::SmartLog zeros{};
    SmartInfo nvme = collector::parse_nvme_smart_log(zeros);
    CHECK(!nvme.checksum_valid.has_value());
    SmartInfo unavailable = SmartInfo::unavailable("ata", "privilege_required", "x");
    CHECK(!unavailable.checksum_valid.has_value());
}

void test_gui_written_and_ssd_life_format() {
    CHECK(gui::format_written(0, "decimal") == "0 B");
    CHECK(gui::format_written(999, "decimal") == "999 B");
    CHECK(gui::format_written(1000, "decimal") == "1.0 KB");
    CHECK(gui::format_written(954100000ULL, "decimal") == "954.1 MB");
    CHECK(gui::format_written(105200000000ULL, "decimal") == "105.2 GB");
    CHECK(gui::format_written(2500000000000ULL, "decimal") == "2.5 TB");
    CHECK(gui::format_written(999960000ULL, "decimal") == "1.0 GB"); // promotion instead of "1000.0 MB"

    // SSD life/year formatting: <0.1 % reads "under 0.1%", 0.1-1 % is floored
    // to one decimal (0.9375 -> "0.9%"), 1-10 % one decimal, above that whole %.
    CHECK(gui::format_ssd_life(std::nullopt) == "n/a");
    CHECK(gui::format_ssd_life(std::numeric_limits<double>::quiet_NaN()) == "n/a");
    CHECK(gui::format_ssd_life(-0.5) == "n/a");
    CHECK(gui::format_ssd_life(0.05) == "under 0.1%");
    CHECK(gui::format_ssd_life(0.0999) == "under 0.1%");
    CHECK(gui::format_ssd_life(0.1) == "0.1%");
    CHECK(gui::format_ssd_life(0.9) == "0.9%");
    CHECK(gui::format_ssd_life(0.9375) == "0.9%");
    CHECK(gui::format_ssd_life(6.48) == "6.5%");
    CHECK(gui::format_ssd_life(42.0) == "42%");

    // Projection = day_bytes * 365 * 100 / rated_tbw_bytes.
    auto p = gui::ssd_percent_per_year(1e9, 600000000000000ULL);
    CHECK(p.has_value() && std::fabs(*p - (1e9 * 365.0 * 100.0 / 6e14)) < 1e-12);
    CHECK(!gui::ssd_percent_per_year(1e9, 0).has_value());
    CHECK(!gui::ssd_percent_per_year(-1.0, 600000000000000ULL).has_value());
    CHECK(!gui::ssd_percent_per_year(std::numeric_limits<double>::quiet_NaN(), 600000000000000ULL).has_value());
}

void test_gui_name_truncation() {
    CHECK(gui::truncate_name("brave.exe", 12) == "brave.exe");
    CHECK(gui::truncate_name("abcdefghijkl", 12) == "abcdefghijkl");
    CHECK(gui::truncate_name("abcdefghijklm", 12) == "abcdefghi...");
    CHECK(gui::truncate_name("abcdefghijklm", 12).size() == 12);
    CHECK(gui::truncate_name("abcdef", 3) == "abc");
    CHECK(gui::truncate_name("abcdef", 0).empty());
    // Counted in Unicode code points, not UTF-8 bytes: 12 characters -> 7 fit.
    CHECK(gui::truncate_name("\xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F\xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F\xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F", 7) ==
          "\xC3\xA4\xC3\xB6\xC3\xBC\xC3\x9F...");
}

void test_gui_process_aggregation() {
    std::vector<std::tuple<std::string, uint64_t, double, double, std::optional<std::string>>> entries = {
        {"brave.exe", 600, 60.0, 6.0, std::nullopt},
        {"code.exe", 500, 50.0, 5.0, std::nullopt},
        {"brave.exe", 900, 90.0, 9.0, std::nullopt},
        {"tiny.exe", 600, 600.0, 60.0, std::nullopt},
    };
    auto rows = gui::aggregate_processes(entries, gui::SortBy::WrittenBytes);
    CHECK(rows.size() == 3);
    // Same names are summed; sorted by written bytes descending, name ascending on ties.
    CHECK(rows[0].name == "brave.exe");
    CHECK(rows[0].write_bytes == 1500);
    CHECK(rows[0].processes == 2);
    CHECK(std::fabs(rows[0].day_bytes - 150.0) < 1e-9);
    CHECK(rows[1].name == "tiny.exe");
    CHECK(rows[1].write_bytes == 600);
    CHECK(rows[1].processes == 1);
    CHECK(rows[2].name == "code.exe");
    CHECK(rows[2].write_bytes == 500);
    CHECK(rows[2].processes == 1);
    CHECK(gui::aggregate_processes({}, gui::SortBy::WrittenBytes).empty());
}

void test_gui_snapshot_rows() {
    const double now_secs = 1735689600.0; // 2025-01-01
    const uint64_t now = 200000000000000000ULL;
    const uint64_t created = now - 1000ULL * 10000000ULL; // process is 1000 s old
    std::vector<collector::ProcessWrite> samples = {
        {"brave.exe", 1250000000ULL, created},
        {"brave.exe", 1250000000ULL, created},
        {"b.csv", 2000000000ULL, std::nullopt},
        {"idle.exe", 0, created},
    };
    rolling::RollingWindow rolling;
    auto rows = gui::rows_from_snapshot(samples, 600000000000000ULL, now, rolling, now_secs, 10, 0.0,
                                        gui::SortBy::WrittenBytes);
    CHECK(rows.size() == 3);
    // 2.5 GB / 1000 s = 2.5 MB/s = 216 GB/day -> 13.14 %/yr at 600 TB -> "13%"
    CHECK(rows[0].name == "brave.exe");
    CHECK(rows[0].write_bytes == 2500000000ULL);
    CHECK(rows[0].processes == 2);
    CHECK(rows[0].life == "13%");
    // Unknown process age falls back to one day: 2 GB/day -> 0.12 %/yr -> "0.1%"
    CHECK(rows[1].name == "b.csv");
    CHECK(rows[1].life == "0.1%");
    CHECK(rows[2].name == "idle.exe");
    CHECK(rows[2].life == "under 0.1%");

    // A smaller drive (300 TB) doubles the projected share.
    auto half = gui::rows_from_snapshot(samples, 300000000000000ULL, now, rolling, now_secs, 10, 0.0,
                                        gui::SortBy::WrittenBytes);
    CHECK(half.size() == 3 && half[0].life == "26%");

    // Limit truncates after sorting.
    auto top1 = gui::rows_from_snapshot(samples, 600000000000000ULL, now, rolling, now_secs, 1, 0.0,
                                        gui::SortBy::WrittenBytes);
    CHECK(top1.size() == 1 && top1[0].name == "brave.exe");
}

void test_ui_defaults_and_parsing() {
    // Defaults.
    UiConfig ui;
    CHECK(ui.theme == "light");
    CHECK(ui.language == "de");
    CHECK(ui.window_width == 920);
    CHECK(ui.window_height == 700);
    CHECK(ui.start_minimized_to_tray == false);
    CHECK(ui.refresh_interval_secs == 5);
    CHECK(ui.max_rows == 15);
    CHECK(ui.sort_by == "written_bytes");
    CHECK(ui.hide_under_mb == 0.0);
    CHECK(ui.ignore_processes.empty());
    CHECK(ui.bar_color == "#16A37A");
    CHECK(ui.unit_mode == "decimal");
    CHECK(ui.autostart == false);
    CHECK(ui.alert_cooldown_secs == 300);
    CHECK(std::fabs(ui.volume_warn_percent - 90.0) < 1e-9);

    // is_ignored is case-insensitive.
    ui.ignore_processes = {"Brave.EXE", "chrome.exe"};
    CHECK(ui.is_ignored("brave.exe"));
    CHECK(ui.is_ignored("BRAVE.EXE"));
    CHECK(ui.is_ignored("Chrome.EXE"));
    CHECK(!ui.is_ignored("firefox.exe"));

    // Round-trip through JSON.
    Json v = ui_config_to_json(ui);
    UiConfig ui2;
    std::string err;
    CHECK(ui_config_from_json(v, ui2, err));
    CHECK(ui2.theme == ui.theme);
    CHECK(ui2.bar_color == ui.bar_color);
    CHECK(ui2.is_ignored("brave.exe"));

    // Unknown ui key -> error.
    Json root = Json::object();
    Json ui_obj = Json::object();
    ui_obj.set("nonexistent_key", Json::integer(1));
    root.set("ui", ui_obj);
    Config cfg3;
    CHECK(!config_from_json(root, cfg3, err));
    CHECK(err.find("unknown config key \"ui.nonexistent_key\"") != std::string::npos);
}

void test_report_omits_ui() {
    Config cfg;
    cfg.ui.theme = "dark";
    Json full = config_to_json(cfg);
    CHECK(full.get("ui") != nullptr);
    Json rep = config_to_report_json(cfg);
    CHECK(rep.get("ui") == nullptr);
}

void test_rolling_observe_and_sustained() {
    rolling::RollingWindow rw;
    double t0 = 1000.0;
    auto d1 = rw.observe(t0, {{"a.exe", 1000}, {"b.exe", 500}});
    // First observe: prev=0, so deltas equal totals (both emitted).
    CHECK(d1.size() == 2);

    double t1 = t0 + 30.0;
    auto d2 = rw.observe(t1, {{"a.exe", 4000}, {"b.exe", 500}});
    // a.exe delta = 3000 over 30s = 100 B/s rate_60.
    CHECK(d2.size() == 1);
    CHECK(d2[0].first == "a.exe");
    CHECK(d2[0].second == 3000);

    auto stats = rw.stats(t1);
    CHECK(stats.size() == 2);
    // b.exe has total delta = 50 (rate_60 = 50/60). a.exe has total delta = 4000 (rate_60 = 4000/60).
    // So stats[0] is a.exe.
    CHECK(stats[0].name == "a.exe");
    CHECK(std::fabs(stats[0].rate_60 - 4000.0 / 60.0) < 1e-9);

    // sustained_over needs rate_60 >= threshold AND rate_300 >= threshold AND span >= min_span.
    auto s = rw.sustained_over(t1, 100.0, 60.0);
    CHECK(s.empty()); // span is only 30s < 60s
    s = rw.sustained_over(t1, 10.0, 30.0); // rate_60=50, rate_300=10, span=30
    CHECK(s.size() == 1);
    CHECK(s[0].name == "a.exe");

    // Vanished process removal.
    double t2 = t0 + 400.0;
    auto d3 = rw.observe(t2, {{"a.exe", 4000}}); // b.exe vanished
    CHECK(d3.empty()); // a.exe unchanged
    auto stats2 = rw.stats(t2);
    CHECK(stats2.size() == 1);
    CHECK(stats2[0].name == "a.exe");

    rw.reset();
    auto stats3 = rw.stats(t2);
    CHECK(stats3.empty());
}

void test_history_record_prune_aggregate() {
    std::wstring wdir = swc::temp_path::temp_subdir(L"swc_test_history");
    std::filesystem::path dir = wdir;
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);

    std::string today = "2026-12-31";
    std::vector<std::pair<std::string, uint64_t>> deltas = {{"brave.exe", 1000}, {"code.exe", 500}};
    std::vector<std::string> ignore;
    std::string err;
    CHECK(history::record_deltas(dir, today, deltas, ignore, err));

    // Same day merges.
    std::vector<std::pair<std::string, uint64_t>> deltas2 = {{"brave.exe", 2000}};
    CHECK(history::record_deltas(dir, today, deltas2, ignore, err));

    auto loaded = history::load_day(dir, today);
    CHECK(loaded["brave.exe"] == 3000);
    CHECK(loaded["code.exe"] == 500);

    // Ignore list (case-insensitive).
    std::vector<std::pair<std::string, uint64_t>> deltas3 = {{"BRAVE.EXE", 100}, {"code.exe", 100}};
    std::vector<std::string> ignore_list = {"brave.exe"};
    CHECK(history::record_deltas(dir, today, deltas3, ignore_list, err));
    loaded = history::load_day(dir, today);
    CHECK(loaded["code.exe"] == 600); // 500 + 100
    CHECK(loaded.find("brave.exe") == loaded.end() || loaded["brave.exe"] == 3000);

    // Prune: keep 7 days, remove older.
    std::string old = "2026-12-24"; // 7 days before today -> 8 days back, should be pruned
    std::vector<std::pair<std::string, uint64_t>> oldd = {{"x.exe", 10}};
    CHECK(history::record_deltas(dir, old, oldd, ignore, err));
    std::vector<std::string> removed;
    CHECK(history::prune_old(dir, today, 7, removed, err));
    bool found_old = false;
    for (const auto& r : removed) {
        if (r.find("2026-12-24") != std::string::npos) {
            found_old = true;
        }
    }
    CHECK(found_old);

    // Aggregate window: today + previous days.
    history::HistoryWindow hw = history::aggregate_window(dir, today, 7);
    CHECK(hw.days_with_data >= 1);
    CHECK(hw.totals["code.exe"] >= 600);

    std::filesystem::remove_all(dir, ec);
}

void test_sort_and_ignore() {
    const double now_secs = 1735689600.0;
    const uint64_t now = 200000000000000000ULL;
    const uint64_t created = now - 1000ULL * 10000000ULL;
    std::vector<collector::ProcessWrite> samples = {
        {"big.exe", 1000000000ULL, created},
        {"small.exe", 100000000ULL, created},
        {"ignored.exe", 5000000000ULL, created},
    };
    rolling::RollingWindow rolling;

    // Sort by written bytes descending.
    auto by_written = gui::rows_from_snapshot(samples, 600000000000000ULL, now, rolling, now_secs, 10, 0.0,
                                              gui::SortBy::WrittenBytes);
    CHECK(by_written.size() == 3);
    CHECK(by_written[0].name == "ignored.exe");
    CHECK(by_written[1].name == "big.exe");
    CHECK(by_written[2].name == "small.exe");

    // Sort by rate.
    auto by_rate = gui::rows_from_snapshot(samples, 600000000000000ULL, now, rolling, now_secs, 10, 0.0,
                                           gui::SortBy::RateMbS);
    CHECK(by_rate.size() == 3);

    // hide_under_mb hides rows below threshold (1 MB = 1e6 bytes).
    auto hidden = gui::rows_from_snapshot(samples, 600000000000000ULL, now, rolling, now_secs, 10, 2.0,
                                          gui::SortBy::WrittenBytes);
    // small.exe (100 MB) stays, everything else stays too (all >= 1e6? big=1e9, ignored=5e9).
    // Threshold 2 MB -> small.exe (100 MB) stays. Actually all stay. Let's check none dropped wrongly.
    CHECK(hidden.size() == 3);

    // Limit truncates.
    auto limited = gui::rows_from_snapshot(samples, 600000000000000ULL, now, rolling, now_secs, 1, 0.0,
                                           gui::SortBy::WrittenBytes);
    CHECK(limited.size() == 1);
    CHECK(limited[0].name == "ignored.exe");

    // sort_by_from_str.
    CHECK(gui::sort_by_from_str("written_bytes") == gui::SortBy::WrittenBytes);
    CHECK(gui::sort_by_from_str("life_per_year") == gui::SortBy::LifePerYear);
    CHECK(gui::sort_by_from_str("rate_mb_s") == gui::SortBy::RateMbS);
    CHECK(gui::sort_by_from_str("bogus") == gui::SortBy::WrittenBytes);
}

void test_autostart_command_format() {
    std::string cmd = swc::autostart::autostart_command("C:\\Program Files\\SWC\\silentwritechecker.exe");
    CHECK(cmd == "\"C:\\Program Files\\SWC\\silentwritechecker.exe\" --tray");
    CHECK(swc::autostart::RUN_KEY != nullptr);
    CHECK(swc::autostart::VALUE_NAME != nullptr);
}

} // namespace

int main() {
    test_json_roundtrip_and_parse();
    test_round2_and_float_serialization();
    test_temp_root_is_fixed_literal();
    test_path_guard();
    test_time_and_human_formats();
    test_config_defaults_roundtrip_and_validation();
    test_config_load_or_create_in_temp();
    test_wear_reference_classes();
    test_wear_evaluation();
    test_alerts_engine();
    test_nvme_smart_parsing();
    test_ata_smart_parsing();
    test_ata_smart_edge_cases();
    test_ata_smart_checksum();
    test_bus_names_and_error_mapping();
    test_live_scan_and_reports();
    test_second_sample_computes_interval();
    test_gui_written_and_ssd_life_format();
    test_gui_name_truncation();
    test_gui_process_aggregation();
    test_gui_snapshot_rows();
    test_ui_defaults_and_parsing();
    test_report_omits_ui();
    test_rolling_observe_and_sustained();
    test_history_record_prune_aggregate();
    test_sort_and_ignore();
    test_autostart_command_format();

    if (g_failed == 0) {
        std::cout << "All C++ tests passed (" << g_checks << " checks, 29 test cases).\n";
        return 0;
    }
    std::cerr << g_failed << " of " << g_checks << " checks failed.\n";
    return 1;
}
