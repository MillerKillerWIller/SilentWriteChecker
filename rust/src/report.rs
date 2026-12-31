//! JSON and text report rendering + export below the workspace TEMP directory.

use crate::alerts::Alert;
use crate::collector::{AlertRecord, DiskSample, ProcRow, SampleReport, SmartInfo, Telemetry, VolumeInfo};
use crate::config::Config;
use crate::json::Json;
use crate::sys;
use crate::util;
use crate::wear::WearInfo;
use std::path::{Path, PathBuf};

pub const LIMITATIONS: [&str; 7] = [
    "Process I/O counters (GetProcessIoCounters) cover all I/O types (file, device, network), not only disk writes.",
    "Process counters are polled snapshots; very short-lived processes between samples can be missed.",
    "SATA SMART uses ATA pass-through (IOCTL_ATA_PASS_THROUGH) and requires an elevated (administrator) process; otherwise status is privilege_required.",
    "NVMe SMART uses log page 0x02 via IOCTL_STORAGE_QUERY_PROPERTY; availability depends on the storage driver.",
    "Disk telemetry (IOCTL_DISK_PERFORMANCE) counts bytes since boot and resets on reboot.",
    "USB bridges, RAID, virtual and other non-standard controllers may not expose SMART or accurate disk telemetry.",
    "No per-file write tracking (no ETW); lifetime write counters are only available where SMART reports them.",
];

fn is_ssd_json(v: Option<bool>) -> Json {
    match v {
        Some(b) => Json::Bool(b),
        None => Json::Null,
    }
}

fn opt_bool(v: Option<bool>) -> Json {
    match v {
        Some(b) => Json::Bool(b),
        None => Json::Null,
    }
}

fn smart_json(s: &SmartInfo) -> Json {
    let mut o = Json::obj();
    o.set("source", Json::str(&s.source));
    o.set("status", Json::str(&s.status));
    o.set("error", Json::opt_string(&s.error));
    o.set("temperature_c", Json::opt_f64(s.temperature_c));
    o.set("percentage_used", Json::opt_f64(s.percentage_used));
    o.set("data_units_written", Json::opt_u64(s.data_units_written));
    o.set("lifetime_writes_bytes", Json::opt_u64(s.lifetime_writes_bytes));
    o.set("power_on_hours", Json::opt_u64(s.power_on_hours));
    o.set("power_cycles", Json::opt_u64(s.power_cycles));
    o.set("unsafe_shutdowns", Json::opt_u64(s.unsafe_shutdowns));
    o.set("media_errors", Json::opt_u64(s.media_errors));
    o.set("critical_warning", Json::opt_u32(s.critical_warning));
    o.set("checksum_valid", opt_bool(s.checksum_valid));
    let mut attrs = Json::arr();
    for a in &s.attrs {
        let mut ao = Json::obj();
        ao.set("id", Json::Int(a.id as i64));
        ao.set("name", Json::str(&a.name));
        ao.set("value", Json::Int(a.value as i64));
        ao.set("worst", Json::Int(a.worst as i64));
        ao.set("raw", Json::Int(a.raw as i64));
        attrs.push(ao);
    }
    o.set("ata_attributes", attrs);
    o
}

fn telemetry_json(t: &Telemetry) -> Json {
    let mut o = Json::obj();
    o.set("status", Json::str(&t.status));
    o.set("error", Json::opt_string(&t.error));
    o.set("bytes_read_total", Json::Int(t.bytes_read_total as i64));
    o.set("bytes_written_total", Json::Int(t.bytes_written_total as i64));
    o.set("read_count", Json::Int(t.read_count as i64));
    o.set("write_count", Json::Int(t.write_count as i64));
    o.set("bytes_read_delta", Json::Int(t.bytes_read_delta as i64));
    o.set("bytes_written_delta", Json::Int(t.bytes_written_delta as i64));
    o.set("read_bytes_per_sec", Json::flt(t.read_bytes_per_sec));
    o.set("write_bytes_per_sec", Json::flt(t.write_bytes_per_sec));
    o.set("elapsed_secs", Json::flt(t.elapsed_secs));
    o
}

fn wear_json(w: &WearInfo) -> Json {
    let mut o = Json::obj();
    o.set("rated_tbw_bytes", Json::Int(w.rated_tbw_bytes as i64));
    o.set("lifetime_writes_bytes", Json::opt_u64(w.lifetime_writes_bytes));
    o.set("endurance_used_percent", Json::opt_f64(w.endurance_used_percent));
    o.set("drive_percentage_used", Json::opt_f64(w.drive_percentage_used));
    o.set("lifetime_avg_bytes_per_day", Json::opt_f64(w.lifetime_avg_bytes_per_day));
    o.set("projection_basis", Json::str(w.projection_basis));
    o.set("projected_bytes_per_day", Json::opt_f64(w.projected_bytes_per_day));
    o.set("percent_per_year", Json::opt_f64(w.percent_per_year));
    o.set("share_a_year", Json::str(&w.share_a_year));
    o.set("class", Json::str(w.class));
    o
}

fn alerts_json(alerts: &[Alert]) -> Json {
    let mut arr = Json::arr();
    for a in alerts {
        let mut o = Json::obj();
        o.set("severity", Json::str(a.severity));
        o.set("code", Json::str(a.code));
        o.set("message", Json::str(&a.message));
        arr.push(o);
    }
    arr
}

fn alert_record_json(r: &AlertRecord) -> Json {
    let mut o = Json::obj();
    o.set("sample", Json::Int(r.sample as i64));
    o.set("severity", Json::str(r.severity));
    o.set("code", Json::str(r.code));
    o.set("message", Json::str(&r.message));
    o
}

fn disk_json(d: &DiskSample) -> Json {
    let mut o = Json::obj();
    o.set("index", Json::Int(d.index as i64));
    o.set("model", Json::str(&d.model));
    o.set("serial", Json::str(&d.serial));
    o.set("firmware", Json::str(&d.firmware));
    o.set("bus_type", Json::str(&d.bus_type));
    o.set("is_ssd", is_ssd_json(d.is_ssd));
    o.set("size_bytes", Json::opt_u64(d.size_bytes));
    o.set("smart", smart_json(&d.smart));
    o.set("telemetry", telemetry_json(&d.telemetry));
    o.set("wear", wear_json(&d.wear));
    o.set("alerts", alerts_json(&d.alerts));
    o
}

fn volume_json(v: &VolumeInfo) -> Json {
    let mut o = Json::obj();
    o.set("mount", Json::str(&v.mount));
    o.set("disk_index", Json::opt_u32(v.disk_index));
    o.set("extents_count", Json::Int(v.extents_count as i64));
    o.set("size_bytes", Json::Int(v.size_bytes as i64));
    o.set("free_bytes", Json::Int(v.free_bytes as i64));
    o.set("used_percent", Json::flt(v.used_percent));
    o
}

fn process_json(p: &ProcRow) -> Json {
    let mut o = Json::obj();
    o.set("pid", Json::Int(p.pid as i64));
    o.set("name", Json::str(&p.name));
    o.set("read_bytes_total", Json::Int(p.read_bytes_total as i64));
    o.set("write_bytes_total", Json::Int(p.write_bytes_total as i64));
    o.set("bytes_read_delta", Json::Int(p.bytes_read_delta as i64));
    o.set("bytes_written_delta", Json::Int(p.bytes_written_delta as i64));
    o.set("read_bytes_per_sec", Json::flt(p.read_bytes_per_sec));
    o.set("write_bytes_per_sec", Json::flt(p.write_bytes_per_sec));
    o
}

pub fn host_json() -> Json {
    let mut o = Json::obj();
    o.set("computer_name", Json::str(sys::computer_name()));
    o.set("user", Json::str(sys::user_name()));
    o.set("os_version", Json::str(sys::os_version_string()));
    o.set("elevated", Json::Bool(sys::is_elevated()));
    o.set("process_id", Json::Int(sys::current_process_id() as i64));
    o
}

pub fn build_json(report: &SampleReport, cfg: &Config) -> Json {
    let mut root = Json::obj();
    root.set("tool", Json::str("SilentWriteChecker"));
    root.set("version", Json::str(report.version));
    root.set("implementation", Json::str(report.implementation));
    root.set("schema_version", Json::Int(1));
    root.set("generated_at_utc", Json::str(&report.timestamp_utc));
    root.set("host", host_json());
    root.set("config", cfg.to_report_json());
    root.set("temp_dir", Json::str(crate::temp_path::temp_root().to_string_lossy().to_string()));

    let mut sample = Json::obj();
    sample.set("index", Json::Int(report.sample_index as i64));
    sample.set("timestamp_utc", Json::str(&report.timestamp_utc));
    sample.set("interval_secs", Json::flt(report.interval_secs));
    root.set("sample", sample);

    let mut disks = Json::arr();
    for d in &report.disks {
        disks.push(disk_json(d));
    }
    root.set("disks", disks);

    let mut volumes = Json::arr();
    for v in &report.volumes {
        volumes.push(volume_json(v));
    }
    root.set("volumes", volumes);

    let mut procs = Json::arr();
    for p in &report.processes {
        procs.push(process_json(p));
    }
    root.set("processes", procs);

    let mut session = Json::obj();
    session.set(
        "started_at_utc",
        Json::str(util::format_utc(report.session_started_unix as u64)),
    );
    session.set("elapsed_secs", Json::flt(report.session_elapsed_secs));
    session.set("samples", Json::Int(report.sample_index as i64));
    session.set("total_bytes_written", Json::Int(report.session_total_written as i64));
    session.set("total_bytes_read", Json::Int(report.session_total_read as i64));
    session.set("average_write_bytes_per_sec", Json::flt(report.session_avg_write_bps));
    session.set(
        "last_interval_bytes_written",
        Json::Int(report.session_last_interval_written as i64),
    );
    session.set("last_interval_secs", Json::flt(report.session_last_interval_secs));
    session.set(
        "last_interval_write_bytes_per_sec",
        Json::flt(report.session_last_interval_write_bps),
    );
    session.set("alerts", alerts_json(&report.session_alerts));
    let mut history = Json::arr();
    for r in &report.alert_history {
        history.push(alert_record_json(r));
    }
    session.set("alert_history", history);
    root.set("session", session);

    let mut limits = Json::arr();
    for l in LIMITATIONS {
        limits.push(Json::str(l));
    }
    root.set("limitations", limits);
    root
}

fn yes_no(b: bool) -> &'static str {
    if b {
        "yes"
    } else {
        "no"
    }
}

pub fn render_text(report: &SampleReport, cfg: &Config) -> String {
    let mut s = String::new();
    let elevated = sys::is_elevated();
    s.push_str(&format!(
        "SilentWriteChecker {} ({}) - report\n",
        report.version, report.implementation
    ));
    s.push_str(&format!(
        "Generated: {} (sample #{}, interval {:.2} s)\n",
        report.timestamp_utc, report.sample_index, report.interval_secs
    ));
    s.push_str(&format!(
        "Host: {}\\{} | {} | elevated: {}\n",
        sys::computer_name(),
        sys::user_name(),
        sys::os_version_string(),
        yes_no(elevated)
    ));
    s.push_str(&format!("Temp dir: {}\n", crate::temp_path::temp_root().to_string_lossy()));
    s.push_str(&format!(
        "Thresholds: rated {:.0} TB | daily volume {} | process rate {} | temp warn/crit {:.1}/{:.1} C | endurance warn/crit {:.1}/{:.1} %\n",
        cfg.rated_tbw_bytes as f64 / 1e12,
        util::human_bytes(cfg.daily_volume_alert_bytes),
        util::human_rate(cfg.process_write_rate_alert_bytes_per_sec),
        cfg.temp_warn_c,
        cfg.temp_crit_c,
        cfg.endurance_warn_percent,
        cfg.endurance_crit_percent
    ));

    s.push_str(&format!("\nDISKS ({})\n", report.disks.len()));
    for d in &report.disks {
        s.push_str(&format!(
            "[{}] {} | {} | {} | {} | FW {} | SN {}\n",
            d.index,
            d.model,
            d.bus_type,
            match d.is_ssd {
                Some(true) => "SSD",
                Some(false) => "HDD",
                None => "unknown media",
            },
            d.size_bytes.map(util::human_bytes).unwrap_or_else(|| "unknown size".to_string()),
            if d.firmware.is_empty() { "n/a" } else { &d.firmware },
            if d.serial.is_empty() { "n/a" } else { &d.serial }
        ));
        // SMART
        let sm = &d.smart;
        if sm.status == "ok" {
            s.push_str(&format!("    SMART : {} | ok", sm.source));
            if let Some(t) = sm.temperature_c {
                s.push_str(&format!(" | temp {:.2} C", t));
            }
            if let Some(p) = sm.percentage_used {
                s.push_str(&format!(" | drive used {:.2} %", p));
            }
            if let Some(w) = sm.lifetime_writes_bytes {
                s.push_str(&format!(" | lifetime writes {} ({} B)", util::human_bytes(w), w));
            }
            if let Some(h) = sm.power_on_hours {
                s.push_str(&format!(" | power-on {} h", h));
            }
            if let Some(pc) = sm.power_cycles {
                s.push_str(&format!(" | power cycles {}", pc));
            }
            if let Some(me) = sm.media_errors {
                s.push_str(&format!(" | media errors {}", me));
            }
            match sm.checksum_valid {
                Some(true) => s.push_str(" | checksum valid"),
                Some(false) => s.push_str(" | checksum INVALID (data kept)"),
                None => {}
            }
            s.push('\n');
        } else {
            s.push_str(&format!(
                "    SMART : {} | {}{}\n",
                sm.source,
                sm.status,
                sm.error
                    .as_ref()
                    .map(|e| format!(" | {}", e))
                    .unwrap_or_default()
            ));
        }
        // Telemetry
        let t = &d.telemetry;
        if t.status == "ok" {
            s.push_str(&format!(
                "    WRITE : {} total since boot | delta {} | {} | {} writes | {} reads\n",
                util::human_bytes(t.bytes_written_total),
                util::human_bytes(t.bytes_written_delta),
                util::human_rate(t.write_bytes_per_sec),
                t.write_count,
                t.read_count
            ));
        } else {
            s.push_str(&format!(
                "    WRITE : telemetry {}{}\n",
                t.status,
                t.error.as_ref().map(|e| format!(" | {}", e)).unwrap_or_default()
            ));
        }
        // Wear
        let w = &d.wear;
        s.push_str(&format!(
            "    WEAR  : class {} | share {} | basis {} | projected {} | {:.2} %/year | endurance used {}\n",
            w.class,
            w.share_a_year,
            w.projection_basis,
            w.projected_bytes_per_day
                .map(|b| format!("{}/day", util::human_bytes(b.round() as u64)))
                .unwrap_or_else(|| "n/a".to_string()),
            w.percent_per_year.unwrap_or(0.0),
            w.endurance_used_percent
                .map(|p| format!("{:.2} %", p))
                .unwrap_or_else(|| "n/a".to_string())
        ));
        for a in &d.alerts {
            s.push_str(&format!("    ALERT : [{}] {} - {}\n", a.severity, a.code, a.message));
        }
    }

    s.push_str(&format!("\nVOLUMES ({})\n", report.volumes.len()));
    for v in &report.volumes {
        s.push_str(&format!(
            "  {} -> disk {} | {} | free {} | used {:.2} %\n",
            v.mount,
            v.disk_index
                .map(|d| d.to_string())
                .unwrap_or_else(|| "n/a".to_string()),
            util::human_bytes(v.size_bytes),
            util::human_bytes(v.free_bytes),
            v.used_percent
        ));
    }

    s.push_str(&format!(
        "\nTOP PROCESSES ({} listed, {} inaccessible)\n",
        report.processes.len(),
        report.processes_inaccessible
    ));
    for p in &report.processes {
        s.push_str(&format!(
            "  {} | delta {} | total writes {} | {} (pid {})\n",
            util::human_rate(p.write_bytes_per_sec),
            util::human_bytes(p.bytes_written_delta),
            util::human_bytes(p.write_bytes_total),
            p.name,
            p.pid
        ));
    }

    s.push_str("\nSESSION\n");
    s.push_str(&format!(
        "  elapsed {:.2} s | samples {} | total written {} | avg {} | last interval {} in {:.2} s ({})\n",
        report.session_elapsed_secs,
        report.sample_index,
        util::human_bytes(report.session_total_written),
        util::human_rate(report.session_avg_write_bps),
        util::human_bytes(report.session_last_interval_written),
        report.session_last_interval_secs,
        util::human_rate(report.session_last_interval_write_bps)
    ));
    if report.session_alerts.is_empty() {
        s.push_str("  no active session alerts\n");
    } else {
        for a in &report.session_alerts {
            s.push_str(&format!("  ALERT : [{}] {} - {}\n", a.severity, a.code, a.message));
        }
    }
    if !report.alert_history.is_empty() {
        s.push_str(&format!("  alert history entries: {}\n", report.alert_history.len()));
    }

    s.push_str("\nLIMITATIONS\n");
    for l in LIMITATIONS {
        s.push_str(&format!("  - {}\n", l));
    }
    s
}

/// Writes JSON and/or text reports for each stem below `out_dir`.
/// Returns every written file path.
pub fn write_reports(
    report: &SampleReport,
    cfg: &Config,
    out_dir: &Path,
    stems: &[String],
) -> Result<Vec<PathBuf>, String> {
    std::fs::create_dir_all(out_dir)
        .map_err(|e| format!("cannot create report directory {}: {}", out_dir.display(), e))?;
    let json_text = if cfg.report_format == "json" || cfg.report_format == "both" {
        Some(build_json(report, cfg).to_pretty())
    } else {
        None
    };
    let text = if cfg.report_format == "text" || cfg.report_format == "both" {
        Some(render_text(report, cfg))
    } else {
        None
    };
    let mut written = Vec::new();
    for stem in stems {
        if let Some(j) = &json_text {
            let path = out_dir.join(format!("{}.json", stem));
            std::fs::write(&path, j).map_err(|e| format!("cannot write {}: {}", path.display(), e))?;
            written.push(path);
        }
        if let Some(t) = &text {
            let path = out_dir.join(format!("{}.txt", stem));
            std::fs::write(&path, t).map_err(|e| format!("cannot write {}: {}", path.display(), e))?;
            written.push(path);
        }
    }
    Ok(written)
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::collector::{Session, take_sample};

    #[test]
    fn json_report_contains_expected_schema_and_disk_entries() {
        let cfg = Config::default();
        let mut session = Session::new();
        let report = take_sample(&mut session, &cfg);
        let json = build_json(&report, &cfg);
        assert_eq!(json.get("tool").and_then(|v| v.as_str()), Some("SilentWriteChecker"));
        assert_eq!(json.get("implementation").and_then(|v| v.as_str()), Some("rust"));
        assert_eq!(json.get("schema_version").and_then(|v| v.as_i64()), Some(1));
        assert!(json.get("host").and_then(|h| h.get("elevated")).is_some());
        assert_eq!(json.get("config").and_then(|c| c.get("log_level")).and_then(|v| v.as_str()), Some("info"));
        assert_eq!(
            json.get("temp_dir").and_then(|v| v.as_str()),
            Some(crate::temp_path::WORKSPACE_TEMP)
        );
        let disks = match json.get("disks") {
            Some(Json::Arr(a)) => a,
            _ => panic!("disks array missing"),
        };
        assert!(!disks.is_empty(), "expected at least one physical disk");
        for d in disks {
            for key in ["index", "model", "bus_type", "smart", "telemetry", "wear", "alerts"] {
                assert!(d.get(key).is_some(), "missing disk key {}", key);
            }
            assert!(d.get("wear").and_then(|w| w.get("class")).is_some());
        }
        assert!(json.get("volumes").is_some());
        assert!(json.get("processes").is_some());
        assert!(json.get("session").and_then(|s| s.get("alerts")).is_some());
        assert!(json.get("limitations").is_some());
        // Must round-trip through our own parser
        let text = json.to_pretty();
        let reparsed = Json::parse(&text).expect("report JSON must parse");
        assert_eq!(reparsed.get("tool").and_then(|v| v.as_str()), Some("SilentWriteChecker"));
    }

    #[test]
    fn text_report_contains_core_sections() {
        let cfg = Config::default();
        let mut session = Session::new();
        let report = take_sample(&mut session, &cfg);
        let text = render_text(&report, &cfg);
        for needle in ["DISKS (", "SMART :", "WRITE :", "WEAR  :", "VOLUMES (", "TOP PROCESSES", "SESSION", "LIMITATIONS"] {
            assert!(text.contains(needle), "text report missing {:?}", needle);
        }
        assert!(text.contains(crate::temp_path::WORKSPACE_TEMP));
    }

    #[test]
    fn write_reports_respects_format_and_stays_in_temp() {
        let cfg = Config::default();
        let mut session = Session::new();
        let report = take_sample(&mut session, &cfg);
        let dir = crate::temp_path::temp_subdir("unit-test-reports");
        let _ = std::fs::remove_dir_all(&dir);
        let written = write_reports(&report, &cfg, &dir, &["sample".to_string()]).expect("write");
        assert_eq!(written.len(), 2);
        for p in &written {
            assert!(p.starts_with(crate::temp_path::temp_root()));
            assert!(p.exists());
        }
        let json_text = std::fs::read_to_string(dir.join("sample.json")).unwrap();
        assert!(Json::parse(&json_text).is_ok());
        let _ = std::fs::remove_dir_all(&dir);
    }
}
