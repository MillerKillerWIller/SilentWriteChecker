//! Alert rules (SMART health, temperature, endurance, wear projection,
//! session write volume, per-process write rate).

use crate::collector::{DiskSample, ProcRow};
use crate::config::Config;
use crate::util;
use crate::wear::WearInfo;

#[derive(Clone, Debug, PartialEq)]
pub struct Alert {
    pub severity: &'static str, // "critical" | "warning" | "info"
    pub code: &'static str,
    pub message: String,
}

fn alert(severity: &'static str, code: &'static str, message: String) -> Alert {
    Alert {
        severity,
        code,
        message,
    }
}

pub fn evaluate_disk(cfg: &Config, disk: &DiskSample, wear: &WearInfo) -> Vec<Alert> {
    let mut out = Vec::new();
    let s = &disk.smart;

    if s.status == "ok" {
        if let Some(cw) = s.critical_warning {
            if cw != 0 {
                out.push(alert(
                    "critical",
                    "SMART_CRITICAL_WARNING",
                    format!("NVMe critical warning bits set: 0x{:02x}", cw),
                ));
            }
        }
        if let Some(t) = s.temperature_c {
            if t >= cfg.temp_crit_c {
                out.push(alert(
                    "critical",
                    "SMART_TEMPERATURE_CRITICAL",
                    format!(
                        "Temperature {:.2} C >= critical threshold {:.2} C",
                        t, cfg.temp_crit_c
                    ),
                ));
            } else if t >= cfg.temp_warn_c {
                out.push(alert(
                    "warning",
                    "SMART_TEMPERATURE_WARNING",
                    format!("Temperature {:.2} C >= warning threshold {:.2} C", t, cfg.temp_warn_c),
                ));
            }
        }
        if let Some(p) = s.percentage_used {
            if p >= cfg.endurance_crit_percent {
                out.push(alert(
                    "critical",
                    "ENDURANCE_NVME_USED_CRITICAL",
                    format!("Drive reports {:.2} % endurance used (threshold {:.2} %)", p, cfg.endurance_crit_percent),
                ));
            } else if p >= cfg.endurance_warn_percent {
                out.push(alert(
                    "warning",
                    "ENDURANCE_NVME_USED_WARNING",
                    format!("Drive reports {:.2} % endurance used (threshold {:.2} %)", p, cfg.endurance_warn_percent),
                ));
            }
        }
        if let Some(me) = s.media_errors {
            if me > 0 {
                out.push(alert(
                    "warning",
                    "MEDIA_ERRORS",
                    format!("NVMe controller reports {} media errors", me),
                ));
            }
        }
    }

    if let Some(used) = wear.endurance_used_percent {
        if used >= cfg.endurance_crit_percent {
            out.push(alert(
                "critical",
                "ENDURANCE_BUDGET_CRITICAL",
                format!(
                    "Lifetime writes use {:.2} % of the {:.0} TB reference endurance (threshold {:.2} %)",
                    used,
                    wear.rated_tbw_bytes as f64 / 1e12,
                    cfg.endurance_crit_percent
                ),
            ));
        } else if used >= cfg.endurance_warn_percent {
            out.push(alert(
                "warning",
                "ENDURANCE_BUDGET_WARNING",
                format!(
                    "Lifetime writes use {:.2} % of the {:.0} TB reference endurance (threshold {:.2} %)",
                    used,
                    wear.rated_tbw_bytes as f64 / 1e12,
                    cfg.endurance_warn_percent
                ),
            ));
        }
    }

    if wear.projection_basis != "none" && wear.projection_basis != "not_applicable" {
        if let Some(p) = wear.percent_per_year {
            if wear.class == "urgent" {
                out.push(alert(
                    "critical",
                    "WEAR_PROJECTION_URGENT",
                    format!(
                        "Projected write load {} ({}) -> {:.2} % of rated endurance per year",
                        wear.share_a_year, wear.projection_basis, p
                    ),
                ));
            } else if wear.class == "worth_fixing" {
                out.push(alert(
                    "warning",
                    "WEAR_PROJECTION_WORTH_FIXING",
                    format!(
                        "Projected write load {} ({}) -> {:.2} % of rated endurance per year",
                        wear.share_a_year, wear.projection_basis, p
                    ),
                ));
            }
        }
    }
    out
}

/// Session-level alerts: accumulated write volume and per-process write rate.
pub fn evaluate_session(cfg: &Config, total_written: u64, processes: &[ProcRow], interval_secs: f64) -> Vec<Alert> {
    let mut out = Vec::new();
    if total_written >= cfg.daily_volume_alert_bytes {
        out.push(alert(
            "warning",
            "SESSION_WRITE_VOLUME_HIGH",
            format!(
                "Session writes {} exceed threshold {}",
                util::human_bytes(total_written),
                util::human_bytes(cfg.daily_volume_alert_bytes)
            ),
        ));
    }
    if interval_secs > 0.0 {
        for p in processes {
            if p.write_bytes_per_sec >= cfg.process_write_rate_alert_bytes_per_sec {
                out.push(alert(
                    "warning",
                    "PROCESS_WRITE_RATE_HIGH",
                    format!(
                        "Process {} (pid {}) writes at {} (threshold {})",
                        p.name,
                        p.pid,
                        util::human_rate(p.write_bytes_per_sec),
                        util::human_rate(cfg.process_write_rate_alert_bytes_per_sec)
                    ),
                ));
            }
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::collector::SmartInfo;

    fn disk_with_smart(smart: SmartInfo) -> DiskSample {
        DiskSample {
            index: 0,
            model: "TestDrive".to_string(),
            serial: "S1".to_string(),
            firmware: "F1".to_string(),
            bus_type: "NVMe".to_string(),
            is_ssd: Some(true),
            size_bytes: Some(1_000_000_000_000),
            smart,
            telemetry: Default::default(),
            wear: WearInfo::not_evaluated(600_000_000_000_000),
            alerts: Vec::new(),
        }
    }

    fn ok_smart() -> SmartInfo {
        SmartInfo {
            source: "nvme".to_string(),
            status: "ok".to_string(),
            error: None,
            temperature_c: Some(35.0),
            percentage_used: Some(10.0),
            data_units_written: Some(1000),
            lifetime_writes_bytes: Some(512_000_000),
            power_on_hours: Some(100),
            power_cycles: Some(5),
            unsafe_shutdowns: Some(1),
            media_errors: Some(0),
            critical_warning: Some(0),
            checksum_valid: None,
            attrs: Vec::new(),
        }
    }

    #[test]
    fn healthy_disk_emits_no_alerts() {
        let cfg = Config::default();
        let smart = ok_smart();
        let wear = crate::wear::evaluate(Some(true), cfg.rated_tbw_bytes, smart.lifetime_writes_bytes, smart.percentage_used, smart.power_on_hours, Some(100_000.0));
        let disk = disk_with_smart(smart);
        assert!(evaluate_disk(&cfg, &disk, &wear).is_empty());
    }

    #[test]
    fn critical_temperature_and_warning_threshold() {
        let cfg = Config::default();
        let mut smart = ok_smart();
        smart.temperature_c = Some(71.0);
        let wear = WearInfo::not_evaluated(cfg.rated_tbw_bytes);
        let codes: Vec<&str> = evaluate_disk(&cfg, &disk_with_smart(smart.clone()), &wear).iter().map(|a| a.code).collect();
        assert_eq!(codes, vec!["SMART_TEMPERATURE_WARNING"]);
        smart.temperature_c = Some(85.0);
        let alerts = evaluate_disk(&cfg, &disk_with_smart(smart), &wear);
        assert!(alerts.iter().any(|a| a.code == "SMART_TEMPERATURE_CRITICAL" && a.severity == "critical"));
    }

    #[test]
    fn critical_warning_and_media_errors() {
        let cfg = Config::default();
        let mut smart = ok_smart();
        smart.critical_warning = Some(0x04);
        smart.media_errors = Some(3);
        let wear = WearInfo::not_evaluated(cfg.rated_tbw_bytes);
        let codes: Vec<&str> = evaluate_disk(&cfg, &disk_with_smart(smart), &wear).iter().map(|a| a.code).collect();
        assert!(codes.contains(&"SMART_CRITICAL_WARNING"));
        assert!(codes.contains(&"MEDIA_ERRORS"));
    }

    #[test]
    fn endurance_thresholds_trigger_at_warn_and_crit() {
        let cfg = Config::default();
        let mut smart = ok_smart();
        smart.percentage_used = Some(80.0);
        smart.lifetime_writes_bytes = None;
        let wear = crate::wear::evaluate(Some(true), cfg.rated_tbw_bytes, None, Some(80.0), None, None);
        let alerts = evaluate_disk(&cfg, &disk_with_smart(smart.clone()), &wear);
        assert!(alerts.iter().any(|a| a.code == "ENDURANCE_NVME_USED_WARNING"));
        assert!(!alerts.iter().any(|a| a.severity == "critical"));
        smart.percentage_used = Some(95.0);
        let wear = crate::wear::evaluate(Some(true), cfg.rated_tbw_bytes, None, Some(95.0), None, None);
        let alerts = evaluate_disk(&cfg, &disk_with_smart(smart), &wear);
        assert!(alerts.iter().any(|a| a.code == "ENDURANCE_NVME_USED_CRITICAL"));
    }

    #[test]
    fn session_volume_and_process_rate_alerts() {
        let cfg = Config::default();
        let p_fast = ProcRow {
            pid: 10,
            name: "hog.exe".to_string(),
            read_bytes_total: 0,
            write_bytes_total: 100,
            bytes_read_delta: 0,
            bytes_written_delta: 100,
            read_bytes_per_sec: 0.0,
            write_bytes_per_sec: 60_000_000.0,
        };
        let p_slow = ProcRow {
            pid: 11,
            name: "idle.exe".to_string(),
            write_bytes_per_sec: 10_000.0,
            ..p_fast.clone()
        };
        let alerts = evaluate_session(&cfg, 60_000_000_000, &[p_fast.clone(), p_slow], 1.0);
        let codes: Vec<&str> = alerts.iter().map(|a| a.code).collect();
        assert!(codes.contains(&"SESSION_WRITE_VOLUME_HIGH"));
        assert!(codes.contains(&"PROCESS_WRITE_RATE_HIGH"));
        assert_eq!(codes.iter().filter(|c| **c == "PROCESS_WRITE_RATE_HIGH").count(), 1);
        // First sample (no interval) must not emit rate alerts
        let first = evaluate_session(&cfg, 100, &[p_fast], 0.0);
        assert!(first.is_empty());
    }
}
