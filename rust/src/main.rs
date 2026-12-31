//! SilentWriteChecker (Rust) - SSD wear, SMART and write-telemetry CLI.

mod alerts;
mod autostart;
mod collector;
mod config;
mod gui;
mod history;
mod json;
mod log;
mod report;
mod rolling;
mod sys;
mod temp_path;
mod tray;
mod util;
mod wear;

use autostart::apply as apply_autostart;
use collector::{SampleReport, Session};
use config::Config;
use log::Logger;
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::time::Duration;

const VERSION: &str = env!("CARGO_PKG_VERSION");
const DEFAULT_ITERATIONS: u32 = 0; // 0 = run until interrupted

fn usage() -> String {
    format!(
        "SilentWriteChecker {VERSION} (Rust)\n\
\n\
Usage:\n\
  silentwritechecker scan    [--config <path>] [--out-dir <dir>] [--format json|text|both] [--quiet]\n\
  silentwritechecker monitor [--config <path>] [--out-dir <dir>] [--format json|text|both] [--interval <secs>] [--iterations <n>] [--quiet]\n\
  silentwritechecker config  [--config <path>] [--reset | --autostart on|off]\n\
  silentwritechecker temp-path\n\
  silentwritechecker [--gui]\n\
  silentwritechecker --tray [--config <path>]\n\
  silentwritechecker --help | --version\n\
\n\
Notes:\n\
  * All default files live below {temp}: config.json, reports\\, logs\\, history\\.\n\
  * Custom --config / --out-dir paths must also be inside {temp}.\n\
  * monitor --iterations 0 (default) samples until the process is interrupted.\n\
  * Starting without arguments opens the \"Top writers\" window; --tray runs in the notification area.\n\
  * config --autostart on|off writes/removes the per-user Run entry (\"<exe>\" --tray).\n",
        temp = temp_path::WORKSPACE_TEMP
    )
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(msg) => {
            eprintln!("error: {}", msg);
            ExitCode::from(1)
        }
    }
}

struct Args {
    command: String,
    config: Option<String>,
    out_dir: Option<String>,
    format: Option<String>,
    interval: Option<f64>,
    iterations: Option<u32>,
    quiet: bool,
    reset: bool,
    autostart: Option<String>,
    tray: bool,
}

fn parse_args(raw: &[String]) -> Result<Args, String> {
    if raw.is_empty() {
        return Err(format!("missing command\n\n{}", usage()));
    }
    let mut args = Args {
        command: String::new(),
        config: None,
        out_dir: None,
        format: None,
        interval: None,
        iterations: None,
        quiet: false,
        reset: false,
        autostart: None,
        tray: false,
    };
    let mut i = 0;
    while i < raw.len() {
        let a = &raw[i];
        let take_value = |name: &str, i: &mut usize| -> Result<String, String> {
            *i += 1;
            raw.get(*i)
                .cloned()
                .ok_or_else(|| format!("missing value for {}", name))
        };
        match a.as_str() {
            "--help" | "-h" => {
                args.command = "help".to_string();
            }
            "--version" | "-V" => {
                args.command = "version".to_string();
            }
            "--config" => args.config = Some(take_value("--config", &mut i)?),
            "--out-dir" => args.out_dir = Some(take_value("--out-dir", &mut i)?),
            "--format" => args.format = Some(take_value("--format", &mut i)?),
            "--quiet" => args.quiet = true,
            "--reset" => args.reset = true,
            "--autostart" => {
                if args.tray {
                    return Err("--autostart is only valid for the config command".to_string());
                }
                if !args.command.is_empty() && args.command != "config" {
                    return Err("--autostart is only valid for the config command".to_string());
                }
                let v = take_value("--autostart", &mut i)?;
                if v != "on" && v != "off" {
                    return Err(format!("invalid --autostart value \"{}\" (expected on|off)", v));
                }
                args.autostart = Some(v);
            }
            "--tray" => {
                if !args.command.is_empty() {
                    return Err("--tray cannot be combined with a command".to_string());
                }
                args.tray = true;
            }
            "--interval" => {
                if args.tray {
                    return Err("--interval is only valid for the monitor command".to_string());
                }
                let v = take_value("--interval", &mut i)?;
                let parsed: f64 = v.parse().map_err(|_| format!("invalid --interval value \"{}\"", v))?;
                args.interval = Some(parsed);
            }
            "--iterations" => {
                if args.tray {
                    return Err("--iterations is only valid for the monitor command".to_string());
                }
                let v = take_value("--iterations", &mut i)?;
                let parsed: u32 = v.parse().map_err(|_| format!("invalid --iterations value \"{}\"", v))?;
                args.iterations = Some(parsed);
            }
            other if other.starts_with('-') => return Err(format!("unknown option \"{}\"", other)),
            other => {
                if args.command.is_empty() {
                    args.command = other.to_string();
                } else {
                    return Err(format!("unexpected argument \"{}\"", other));
                }
            }
        }
        i += 1;
    }
    if args.command.is_empty() && !args.tray {
        return Err(format!("missing command\n\n{}", usage()));
    }
    Ok(args)
}

/// Lexically normalises a path (resolves `.` and `..`) and requires it to be
/// inside the workspace TEMP directory.
fn checked_temp_path(raw: &str) -> Result<PathBuf, String> {
    let mut parts: Vec<std::path::Component> = Vec::new();
    for comp in Path::new(raw).components() {
        match comp {
            std::path::Component::CurDir => {}
            std::path::Component::ParentDir => {
                parts.pop();
            }
            other => parts.push(other),
        }
    }
    let mut normalized = PathBuf::new();
    for p in parts {
        normalized.push(p.as_os_str());
    }
    if !normalized.starts_with(temp_path::temp_root()) {
        return Err(format!(
            "refusing path outside workspace TEMP ({}): {}",
            temp_path::WORKSPACE_TEMP,
            raw
        ));
    }
    Ok(normalized)
}

/// A bad ATA SMART checksum is a hint, not a reason to drop parsed data.
fn log_smart_checksum_hints(logger: &Logger, report: &SampleReport) {
    for d in &report.disks {
        if d.smart.checksum_valid == Some(false) {
            logger.warn(&format!(
                "disk {}: ATA SMART checksum is invalid; parsed data was kept",
                d.index
            ));
        }
    }
}

fn summarize(report: &SampleReport) -> String {
    let disk_alerts: usize = report.disks.iter().map(|d| d.alerts.len()).sum();
    format!(
        "sample #{} | disks {} | writes total {} | interval {} ({} in {:.2} s) | alerts disk {} session {}",
        report.sample_index,
        report.disks.len(),
        util::human_bytes(report.session_total_written),
        util::human_rate(report.session_last_interval_write_bps),
        util::human_bytes(report.session_last_interval_written),
        report.session_last_interval_secs,
        disk_alerts,
        report.session_alerts.len()
    )
}

fn run() -> Result<(), String> {
    let raw: Vec<String> = std::env::args().skip(1).collect();

    // Double-click (no arguments) or explicit --gui opens the native window.
    if raw.is_empty() || (raw.len() == 1 && raw[0] == "--gui") {
        return gui::run_gui();
    }

    // Parse remaining cases.
    let args = parse_args(&raw)?;

    // Handle --tray (only alone or with --config).
    if args.tray {
        if !args.command.is_empty() && args.command != "config" {
            return Err("--tray cannot be combined with a command".to_string());
        }
        if args.reset {
            return Err("--reset is only valid for the config command".to_string());
        }
        if args.iterations.is_some() || args.interval.is_some() {
            return Err("--interval/--iterations are only valid for the monitor command".to_string());
        }
        let cfg_path = match &args.config {
            Some(p) => checked_temp_path(p)?,
            None => temp_path::config_path(),
        };
        let log_dir = temp_path::temp_subdir("logs");
        temp_path::ensure_temp_root().map_err(|e| format!("cannot create workspace TEMP: {}", e))?;
        let (cfg, created) = Config::load_or_create(&cfg_path)?;
        let logger = Logger::new(&cfg.log_level, &log_dir)?;
        if created {
            logger.info(&format!("created default config at {}", cfg_path.display()));
        }
        return tray::run_tray(cfg, logger);
    }

    // Handle config --autostart on|off
    if let Some(val) = &args.autostart {
        if args.command != "config" {
            return Err("--autostart is only valid for the config command".to_string());
        }
        let enabled = val == "on";
        apply_autostart(enabled)?;
        let action = if enabled { "enabled" } else { "disabled" };
        println!("autostart {action}");
        return Ok(());
    }

    // Handle --gui combined with other args (error).
    if raw.iter().any(|a| a == "--gui") {
        return Err("--gui cannot be combined with other arguments".to_string());
    }

    // Standard CLI commands.
    match args.command.as_str() {
        "help" => {
            print!("{}", usage());
            return Ok(());
        }
        "version" => {
            println!("SilentWriteChecker {} (rust)", VERSION);
            return Ok(());
        }
        "temp-path" => {
            let root = temp_path::ensure_temp_root().map_err(|e| format!("cannot create temp dir: {}", e))?;
            println!("{}", root.to_string_lossy());
            return Ok(());
        }
        "scan" | "monitor" | "config" => {}
        other => return Err(format!("unknown command \"{}\"\n\n{}", other, usage())),
    }

    let cfg_path = match &args.config {
        Some(p) => checked_temp_path(p)?,
        None => temp_path::config_path(),
    };
    let out_dir = match &args.out_dir {
        Some(p) => checked_temp_path(p)?,
        None => temp_path::temp_subdir("reports"),
    };
    let log_dir = temp_path::temp_subdir("logs");
    temp_path::ensure_temp_root().map_err(|e| format!("cannot create workspace TEMP: {}", e))?;

    if args.command == "config" {
        let (cfg, created) = if args.reset {
            let cfg = Config::default();
            if let Some(parent) = cfg_path.parent() {
                std::fs::create_dir_all(parent)
                    .map_err(|e| format!("cannot create {}: {}", parent.display(), e))?;
            }
            std::fs::write(&cfg_path, cfg.to_json().to_pretty())
                .map_err(|e| format!("cannot write {}: {}", cfg_path.display(), e))?;
            (cfg, true)
        } else {
            Config::load_or_create(&cfg_path)?
        };
        println!("config path: {}", cfg_path.display());
        println!("status: {}", if created { "created with defaults" } else { "loaded" });
        print!("{}", cfg.to_json().to_pretty());
        return Ok(());
    }

    let (mut cfg, created) = Config::load_or_create(&cfg_path)?;
    if let Some(f) = &args.format {
        cfg.report_format = f.clone();
    }
    if let Some(iv) = args.interval {
        cfg.monitor_interval_secs = iv;
    }
    if args.iterations.is_some() && args.command != "monitor" {
        return Err("--iterations is only valid for the monitor command".to_string());
    }
    if args.interval.is_some() && args.command != "monitor" {
        return Err("--interval is only valid for the monitor command".to_string());
    }
    if args.reset {
        return Err("--reset is only valid for the config command".to_string());
    }
    cfg.validate()?;

    let logger = Logger::new(&cfg.log_level, &log_dir)?;
    if created {
        logger.info(&format!("created default config at {}", cfg_path.display()));
    }
    logger.info(&format!(
        "start command={} implementation=rust version={} elevated={} temp={}",
        args.command,
        VERSION,
        sys::is_elevated(),
        temp_path::WORKSPACE_TEMP
    ));

    let mut session = Session::new();
    match args.command.as_str() {
        "scan" => {
            let report = collector::take_sample(&mut session, &cfg);
            log_smart_checksum_hints(&logger, &report);
            let stamp = util::compact_utc(util::now_unix_secs());
            let stems = vec![
                format!("scan-rust-{}", stamp),
                "latest-scan-rust".to_string(),
            ];
            let written = report::write_reports(&report, &cfg, &out_dir, &stems)?;
            let summary = summarize(&report);
            logger.info(&format!("scan {}", summary));
            for p in &written {
                logger.info(&format!("wrote {}", p.display()));
            }
            if args.quiet {
                for p in &written {
                    println!("{}", p.display());
                }
            } else {
                print!("{}", report::render_text(&report, &cfg));
                println!("\nWritten files:");
                for p in &written {
                    println!("  {}", p.display());
                }
            }
            logger.info("scan finished");
        }
        "monitor" => {
            let iterations = args.iterations.unwrap_or(DEFAULT_ITERATIONS);
            let mut sample_no: u32 = 0;
            loop {
                let report = collector::take_sample(&mut session, &cfg);
                log_smart_checksum_hints(&logger, &report);
                sample_no += 1;
                let written = report::write_reports(
                    &report,
                    &cfg,
                    &out_dir,
                    &[format!("monitor-rust")],
                )?;
                let summary = summarize(&report);
                logger.info(&format!("monitor {}", summary));
                for p in &written {
                    logger.debug(&format!("wrote {}", p.display()));
                }
                if !args.quiet {
                    println!("[{}] {}", report.timestamp_utc, summary);
                    for d in &report.disks {
                        if !d.alerts.is_empty() {
                            for a in &d.alerts {
                                println!("    disk {} [{}] {}: {}", d.index, a.severity, a.code, a.message);
                            }
                        }
                    }
                    for a in &report.session_alerts {
                        println!("    session [{}] {}: {}", a.severity, a.code, a.message);
                    }
                    let _ = std::io::Write::flush(&mut std::io::stdout());
                }
                if iterations > 0 && sample_no >= iterations {
                    break;
                }
                std::thread::sleep(Duration::from_secs_f64(cfg.monitor_interval_secs));
            }
            logger.info(&format!("monitor finished after {} sample(s)", sample_no));
        }
        _ => unreachable!("command validated above"),
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn strings(v: &[&str]) -> Vec<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    #[test]
    fn parses_scan_flags() {
        let a = parse_args(&strings(&["scan", "--format", "json", "--quiet", "--iterations", "2"])).unwrap();
        assert_eq!(a.command, "scan");
        assert_eq!(a.format.as_deref(), Some("json"));
        assert!(a.quiet);
        assert_eq!(a.iterations, Some(2));
    }

    #[test]
    fn rejects_unknown_option_and_missing_command() {
        assert!(parse_args(&strings(&["scan", "--bogus"])).is_err());
        assert!(parse_args(&strings(&[])).is_err());
        assert!(parse_args(&strings(&["scan", "--interval", "abc"])).is_err());
        assert!(parse_args(&strings(&["scan", "--format"])).is_err());
    }

    #[test]
    fn parses_tray_and_autostart_flags() {
        let a = parse_args(&strings(&["--tray"])).unwrap();
        assert!(a.tray);
        assert!(a.command.is_empty());

        let a = parse_args(&strings(&["--tray", "--config", "custom.json"])).unwrap();
        assert!(a.tray);
        assert_eq!(a.config.as_deref(), Some("custom.json"));

        let a = parse_args(&strings(&["config", "--autostart", "on"])).unwrap();
        assert_eq!(a.command, "config");
        assert_eq!(a.autostart.as_deref(), Some("on"));

        let a = parse_args(&strings(&["config", "--autostart", "off"])).unwrap();
        assert_eq!(a.autostart.as_deref(), Some("off"));
    }

    #[test]
    fn rejects_invalid_autostart_and_tray_combos() {
        assert!(parse_args(&strings(&["config", "--autostart", "maybe"])).is_err());
        assert!(parse_args(&strings(&["scan", "--tray"])).is_err());
        assert!(parse_args(&strings(&["--tray", "--interval", "1"])).is_err());
        assert!(parse_args(&strings(&["--tray", "--iterations", "2"])).is_err());
        assert!(parse_args(&strings(&["scan", "--autostart", "on"])).is_err());
    }

    #[test]
    fn temp_path_guard_rejects_paths_outside_workspace_temp() {
        let ok = checked_temp_path(r"G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP\reports").unwrap();
        assert!(ok.starts_with(temp_path::temp_root()));
        assert!(checked_temp_path(r"C:\Windows\Temp\evil").is_err());
        assert!(checked_temp_path(r"G:\KI Projekte\Local Projekt\SilentWriteChecker\TEMP\..\outside").is_err());
        assert!(checked_temp_path(r"%TEMP%\x").is_err());
    }
}
