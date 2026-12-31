// SilentWriteChecker (C++) - SSD wear, SMART and write-telemetry CLI.
// Same scope, JSON schema and CLI as the Rust implementation, built directly
// on Win32 APIs without external libraries.

#include "autostart.hpp"
#include "collector.hpp"
#include "config.hpp"
#include "gui.hpp"
#include "json.hpp"
#include "log.hpp"
#include "report.hpp"
#include "temp_path.hpp"
#include "tray.hpp"
#include "types.hpp"
#include "util.hpp"
#include "win.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace swc;

constexpr uint32_t DEFAULT_ITERATIONS = 0; // 0 = run until interrupted

std::string usage() {
    std::string temp = temp_path::to_utf8(temp_path::temp_root());
    return std::string("SilentWriteChecker ") + VERSION + " (C++)\n" +
           "\n"
           "Usage:\n"
           "  silentwritechecker scan    [--config <path>] [--out-dir <dir>] [--format json|text|both] [--quiet]\n"
           "  silentwritechecker monitor [--config <path>] [--out-dir <dir>] [--format json|text|both] [--interval <secs>] [--iterations <n>] [--quiet]\n"
           "  silentwritechecker config  [--config <path>] [--reset] [--autostart on|off]\n"
           "  silentwritechecker temp-path\n"
           "  silentwritechecker --tray [--config <path>]\n"
           "  silentwritechecker --help | --version\n"
           "\n"
           "Notes:\n"
           "  * All default files live below " +
           temp +
           ": config.json, reports\\, logs\\, history\\.\n"
           "  * Custom --config / --out-dir paths must also be inside " +
           temp +
           ".\n"
           "  * monitor --iterations 0 (default) samples until the process is interrupted.\n"
           "  * --tray starts the system tray icon (rolling alerts, history flush). --tray\n"
           "    cannot be combined with scan/monitor/reset/interval/iterations.\n"
           "  * --autostart toggles the per-user Run autostart entry (HKCU\\...\\Run),\n"
           "    value \"SilentWriteChecker\" = \"<exe>\" --tray. No admin rights needed.\n";
}

struct Args {
    std::string command;
    std::optional<std::string> config;
    std::optional<std::string> out_dir;
    std::optional<std::string> format;
    std::optional<double> interval;
    std::optional<uint32_t> iterations;
    std::optional<std::string> autostart; // "on" | "off" (config command only)
    bool quiet = false;
    bool reset = false;
    bool tray = false;
};

bool parse_u32(const std::string& s, uint32_t& out) {
    if (s.empty()) {
        return false;
    }
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') {
            return false;
        }
        v = v * 10 + static_cast<uint64_t>(c - '0');
        if (v > 0xFFFFFFFFULL) {
            return false;
        }
    }
    out = static_cast<uint32_t>(v);
    return true;
}

bool parse_double(const std::string& s, double& out) {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !std::isfinite(v)) {
        return false;
    }
    out = v;
    return true;
}

bool parse_args(const std::vector<std::string>& raw, Args& args, std::string& err) {
    if (raw.empty()) {
        err = "missing command\n\n" + usage();
        return false;
    }
    size_t i = 0;
    auto take_value = [&](const std::string& name, std::string& out) -> bool {
        ++i;
        if (i >= raw.size()) {
            err = "missing value for " + name;
            return false;
        }
        out = raw[i];
        return true;
    };
    while (i < raw.size()) {
        const std::string& a = raw[i];
        if (a == "--help" || a == "-h") {
            args.command = "help";
        } else if (a == "--version" || a == "-V") {
            args.command = "version";
        } else if (a == "--config" || a == "--out-dir" || a == "--format" || a == "--interval" ||
                   a == "--iterations") {
            std::string value;
            if (!take_value(a, value)) {
                return false;
            }
            if (a == "--config") {
                args.config = value;
            } else if (a == "--out-dir") {
                args.out_dir = value;
            } else if (a == "--format") {
                args.format = value;
            } else if (a == "--interval") {
                double v = 0.0;
                if (!parse_double(value, v)) {
                    err = "invalid --interval value \"" + value + "\"";
                    return false;
                }
                args.interval = v;
            } else {
                uint32_t v = 0;
                if (!parse_u32(value, v)) {
                    err = "invalid --iterations value \"" + value + "\"";
                    return false;
                }
                args.iterations = v;
            }
        } else if (a == "--quiet") {
            args.quiet = true;
        } else if (a == "--reset") {
            args.reset = true;
        } else if (a == "--tray") {
            args.tray = true;
        } else if (a == "--autostart") {
            std::string value;
            if (!take_value(a, value)) {
                return false;
            }
            if (value != "on" && value != "off") {
                err = "invalid --autostart value \"" + value + "\" (expected on|off)";
                return false;
            }
            args.autostart = value;
        } else if (!a.empty() && a[0] == '-') {
            err = "unknown option \"" + a + "\"";
            return false;
        } else if (args.command.empty()) {
            args.command = a;
        } else {
            err = "unexpected argument \"" + a + "\"";
            return false;
        }
        ++i;
    }
    if (args.command.empty() && !args.tray) {
        err = "missing command\n\n" + usage();
        return false;
    }
    return true;
}

bool checked_temp_path(const std::string& raw, std::wstring& out, std::string& err) {
    std::wstring nerr;
    if (!temp_path::normalize_and_check(temp_path::from_utf8(raw), out, nerr)) {
        err = temp_path::to_utf8(nerr);
        return false;
    }
    return true;
}

// A bad ATA SMART checksum is a hint, not a reason to drop parsed data.
void log_smart_checksum_hints(Logger& logger, const SampleReport& report) {
    for (const auto& d : report.disks) {
        if (d.smart.checksum_valid.has_value() && !*d.smart.checksum_valid) {
            logger.warn("disk " + std::to_string(d.index) +
                        ": ATA SMART checksum is invalid; parsed data was kept");
        }
    }
}

std::string summarize(const SampleReport& report) {
    size_t disk_alerts = 0;
    for (const auto& d : report.disks) {
        disk_alerts += d.alerts.size();
    }
    return "sample #" + std::to_string(report.sample_index) + " | disks " + std::to_string(report.disks.size()) +
           " | writes total " + util::human_bytes(report.session_total_written) + " | interval " +
           util::human_rate(report.session_last_interval_write_bps) + " (" +
           util::human_bytes(report.session_last_interval_written) + " in " +
           util::fmt2(report.session_last_interval_secs) + " s) | alerts disk " + std::to_string(disk_alerts) +
           " session " + std::to_string(report.session_alerts.size());
}

bool run(const std::vector<std::string>& raw_args, std::string& err) {
    Args args;
    if (!parse_args(raw_args, args, err)) {
        return false;
    }

    if (args.command == "help") {
        std::cout << usage();
        return true;
    }
    if (args.command == "version") {
        std::cout << "SilentWriteChecker " << VERSION << " (cpp)\n";
        return true;
    }
    if (args.command == "temp-path") {
        std::wstring terr;
        std::wstring root;
        if (!temp_path::ensure_temp_root(terr)) {
            err = "cannot create temp dir: " + temp_path::to_utf8(terr);
            return false;
        }
        root = temp_path::temp_root();
        std::cout << temp_path::to_utf8(root) << "\n";
        return true;
    }
    if (args.command != "scan" && args.command != "monitor" && args.command != "config" && !args.tray) {
        err = "unknown command \"" + args.command + "\"\n\n" + usage();
        return false;
    }

    // --tray validation: alone or with --config only.
    if (args.tray) {
        if (!args.command.empty()) {
            err = "--tray cannot be combined with a command\n\n" + usage();
            return false;
        }
        if (args.reset) {
            err = "--tray cannot be combined with --reset\n\n" + usage();
            return false;
        }
        if (args.interval.has_value()) {
            err = "--tray cannot be combined with --interval\n\n" + usage();
            return false;
        }
        if (args.iterations.has_value()) {
            err = "--tray cannot be combined with --iterations\n\n" + usage();
            return false;
        }
        const std::wstring* tray_cfg = nullptr;
        std::wstring tray_cfg_path;
        if (args.config.has_value()) {
            tray_cfg_path = temp_path::from_utf8(*args.config);
            tray_cfg = &tray_cfg_path;
        }
        if (!tray::run_tray(tray_cfg, err)) {
            return false;
        }
        return true;
    }

    // --autostart is only valid with the config command.
    if (args.autostart.has_value() && args.command != "config") {
        err = "--autostart is only valid for the config command\n\n" + usage();
        return false;
    }

    std::wstring cfg_path;
    if (args.config.has_value()) {
        if (!checked_temp_path(*args.config, cfg_path, err)) {
            return false;
        }
    } else {
        cfg_path = temp_path::config_path();
    }
    std::wstring out_dir;
    if (args.out_dir.has_value()) {
        if (!checked_temp_path(*args.out_dir, out_dir, err)) {
            return false;
        }
    } else {
        out_dir = temp_path::temp_subdir(L"reports");
    }
    std::wstring log_dir = temp_path::temp_subdir(L"logs");

    {
        std::wstring terr;
        if (!temp_path::ensure_temp_root(terr)) {
            err = "cannot create workspace TEMP: " + temp_path::to_utf8(terr);
            return false;
        }
    }

    if (args.command == "config") {
        Config cfg;
        bool created = false;
        if (args.reset) {
            cfg = Config{};
            std::filesystem::path cp(cfg_path);
            if (cp.has_parent_path()) {
                std::error_code ec;
                std::filesystem::create_directories(cp.parent_path(), ec);
                if (ec) {
                    err = "cannot create " + temp_path::to_utf8(cp.parent_path().wstring()) + ": " + ec.message();
                    return false;
                }
            }
            std::string text = config_to_json(cfg).pretty();
            std::ofstream f(cp, std::ios::binary | std::ios::trunc);
            if (!f) {
                err = "cannot write " + temp_path::to_utf8(cfg_path);
                return false;
            }
            f.write(text.data(), static_cast<std::streamsize>(text.size()));
            f.close();
            if (f.fail()) {
                err = "cannot write " + temp_path::to_utf8(cfg_path);
                return false;
            }
            created = true;
        } else {
            if (!config_load_or_create(cfg_path, cfg, created, err)) {
                return false;
            }
        }
        // --autostart: toggle the per-user Run entry and persist ui.autostart.
        if (args.autostart.has_value()) {
            bool enable = (*args.autostart == "on");
            cfg.ui.autostart = enable;
            std::string werr;
            if (!write_config(cfg_path, cfg, werr)) {
                err = "cannot persist autostart: " + werr;
                return false;
            }
            if (!autostart::apply(enable, werr)) {
                err = "cannot apply autostart: " + werr;
                return false;
            }
        }
        std::cout << "config path: " << temp_path::to_utf8(cfg_path) << "\n";
        std::cout << "status: " << (created ? "created with defaults" : "loaded") << "\n";
        std::cout << config_to_json(cfg).pretty();
        return true;
    }

    Config cfg;
    bool created = false;
    if (!config_load_or_create(cfg_path, cfg, created, err)) {
        return false;
    }
    if (args.format.has_value()) {
        cfg.report_format = *args.format;
    }
    if (args.interval.has_value()) {
        cfg.monitor_interval_secs = *args.interval;
    }
    if (args.iterations.has_value() && args.command != "monitor") {
        err = "--iterations is only valid for the monitor command";
        return false;
    }
    if (args.interval.has_value() && args.command != "monitor") {
        err = "--interval is only valid for the monitor command";
        return false;
    }
    if (args.reset) {
        err = "--reset is only valid for the config command";
        return false;
    }
    if (!config_validate(cfg, err)) {
        return false;
    }

    Logger logger;
    if (!Logger::create(cfg.log_level, log_dir, logger, err)) {
        return false;
    }
    if (created) {
        logger.info("created default config at " + temp_path::to_utf8(cfg_path));
    }
    logger.info("start command=" + args.command + " implementation=cpp version=" + VERSION + " elevated=" +
                (win::is_elevated() ? "true" : "false") + " temp=" +
                temp_path::to_utf8(temp_path::temp_root()));

    collector::Session session;
    if (args.command == "scan") {
        SampleReport report = collector::take_sample(session, cfg);
        log_smart_checksum_hints(logger, report);
        std::string stamp = util::compact_utc(util::now_unix_secs());
        std::vector<std::string> stems = {"scan-cpp-" + stamp, "latest-scan-cpp"};
        std::vector<std::wstring> written;
        if (!report::write_reports(report, cfg, out_dir, stems, written, err)) {
            return false;
        }
        std::string summary = summarize(report);
        logger.info("scan " + summary);
        for (const auto& p : written) {
            logger.info("wrote " + temp_path::to_utf8(p));
        }
        if (args.quiet) {
            for (const auto& p : written) {
                std::cout << temp_path::to_utf8(p) << "\n";
            }
        } else {
            std::cout << report::render_text(report, cfg);
            std::cout << "\nWritten files:\n";
            for (const auto& p : written) {
                std::cout << "  " << temp_path::to_utf8(p) << "\n";
            }
        }
        logger.info("scan finished");
    } else {
        uint32_t iterations = args.iterations.value_or(DEFAULT_ITERATIONS);
        uint32_t sample_no = 0;
        for (;;) {
            SampleReport report = collector::take_sample(session, cfg);
            log_smart_checksum_hints(logger, report);
            ++sample_no;
            std::vector<std::wstring> written;
            if (!report::write_reports(report, cfg, out_dir, {"monitor-cpp"}, written, err)) {
                return false;
            }
            std::string summary = summarize(report);
            logger.info("monitor " + summary);
            for (const auto& p : written) {
                logger.debug("wrote " + temp_path::to_utf8(p));
            }
            if (!args.quiet) {
                std::cout << "[" << report.timestamp_utc << "] " << summary << "\n";
                for (const auto& d : report.disks) {
                    for (const auto& a : d.alerts) {
                        std::cout << "    disk " << d.index << " [" << a.severity << "] " << a.code << ": "
                                  << a.message << "\n";
                    }
                }
                for (const auto& a : report.session_alerts) {
                    std::cout << "    session [" << a.severity << "] " << a.code << ": " << a.message << "\n";
                }
                std::cout.flush();
            }
            if (iterations > 0 && sample_no >= iterations) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::duration<double>(cfg.monitor_interval_secs));
        }
        logger.info("monitor finished after " + std::to_string(sample_no) + " sample(s)");
    }
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        args.push_back(temp_path::to_utf8(argv[i]));
    }
    // No arguments (e.g. double-click) or exactly "--gui" opens the native window.
    // The GUI path detaches from any inherited console via FreeConsole() so a
    // double-clicked executable does not leave an empty console window behind.
    if (args.empty() || (args.size() == 1 && args[0] == "--gui")) {
        return gui::run_gui();
    }
    if (args[0] == "--gui") {
        std::cerr << "error: --gui cannot be combined with other arguments\n";
        return 1;
    }
    std::string err;
    if (!run(args, err)) {
        std::cerr << "error: " << err << "\n";
        return 1;
    }
    return 0;
}
