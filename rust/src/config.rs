//! Configuration model: JSON file at `<TEMP>\config.json`, created with
//! defaults on first run, validated strictly (unknown keys are errors).
//! The optional `"ui"` block controls the GUI, tray and history behaviour.
//! Configs written before the `"ui"` block existed remain valid: every
//! missing UI key falls back to its default.

use crate::json::Json;
use std::path::Path;

#[derive(Clone, Debug, PartialEq)]
pub struct UiConfig {
    /// "light" or "dark".
    pub theme: String,
    /// "de" or "en".
    pub language: String,
    pub window_width: u32,
    pub window_height: u32,
    pub start_minimized_to_tray: bool,
    pub refresh_interval_secs: u32,
    /// Maximum rows shown in the "Top writers" list.
    pub max_rows: usize,
    /// "written_bytes", "life_per_year" or "rate_mb_s".
    pub sort_by: String,
    /// Rows with fewer written bytes than this are hidden (0.0 = show all).
    pub hide_under_mb: f64,
    /// Process names excluded from the list, tray alerts and history.
    pub ignore_processes: Vec<String>,
    /// Bar colour as "#RRGGBB".
    pub bar_color: String,
    /// "decimal" (KB/MB/GB) or "binary" (KiB/MiB/GiB).
    pub unit_mode: String,
    pub autostart: bool,
    pub alert_cooldown_secs: u32,
    pub volume_warn_percent: f64,
}

impl Default for UiConfig {
    fn default() -> Self {
        UiConfig {
            theme: "light".to_string(),
            language: "de".to_string(),
            window_width: 920,
            window_height: 700,
            start_minimized_to_tray: false,
            refresh_interval_secs: 5,
            max_rows: 15,
            sort_by: "written_bytes".to_string(),
            hide_under_mb: 0.0,
            ignore_processes: Vec::new(),
            bar_color: "#16A37A".to_string(),
            unit_mode: "decimal".to_string(),
            autostart: false,
            alert_cooldown_secs: 300,
            volume_warn_percent: 90.0,
        }
    }
}

impl UiConfig {
    pub fn from_json(v: &Json) -> Result<UiConfig, String> {
        let items = match v {
            Json::Obj(items) => items,
            _ => return Err("config \"ui\" must be an object".to_string()),
        };
        let mut ui = UiConfig::default();
        for (raw_key, val) in items {
            let key = format!("ui.{}", raw_key);
            match raw_key.as_str() {
                "theme" => ui.theme = req_string(&key, val)?.to_string(),
                "language" => ui.language = req_string(&key, val)?.to_string(),
                "window_width" => ui.window_width = req_u32(&key, val)?,
                "window_height" => ui.window_height = req_u32(&key, val)?,
                "start_minimized_to_tray" => ui.start_minimized_to_tray = req_bool(&key, val)?,
                "refresh_interval_secs" => ui.refresh_interval_secs = req_u32(&key, val)?,
                "max_rows" => ui.max_rows = req_u32(&key, val)? as usize,
                "sort_by" => ui.sort_by = req_string(&key, val)?.to_string(),
                "hide_under_mb" => ui.hide_under_mb = req_f64(&key, val)?,
                "ignore_processes" => ui.ignore_processes = req_string_list(&key, val)?,
                "bar_color" => ui.bar_color = req_string(&key, val)?.to_string(),
                "unit_mode" => ui.unit_mode = req_string(&key, val)?.to_string(),
                "autostart" => ui.autostart = req_bool(&key, val)?,
                "alert_cooldown_secs" => ui.alert_cooldown_secs = req_u32(&key, val)?,
                "volume_warn_percent" => ui.volume_warn_percent = req_f64(&key, val)?,
                _ => return Err(format!("unknown config key \"ui.{}\"", raw_key)),
            }
        }
        ui.validate()?;
        Ok(ui)
    }

    pub fn validate(&self) -> Result<(), String> {
        if !matches!(self.theme.as_str(), "light" | "dark") {
            return Err("config \"ui.theme\" must be \"light\" or \"dark\"".to_string());
        }
        if !matches!(self.language.as_str(), "de" | "en") {
            return Err("config \"ui.language\" must be \"de\" or \"en\"".to_string());
        }
        if !(480..=10000).contains(&self.window_width) {
            return Err("config \"ui.window_width\" must be between 480 and 10000".to_string());
        }
        if !(360..=10000).contains(&self.window_height) {
            return Err("config \"ui.window_height\" must be between 360 and 10000".to_string());
        }
        if !(1..=3600).contains(&self.refresh_interval_secs) {
            return Err("config \"ui.refresh_interval_secs\" must be between 1 and 3600".to_string());
        }
        if !(1..=200).contains(&self.max_rows) {
            return Err("config \"ui.max_rows\" must be between 1 and 200".to_string());
        }
        if !matches!(self.sort_by.as_str(), "written_bytes" | "life_per_year" | "rate_mb_s") {
            return Err(
                "config \"ui.sort_by\" must be \"written_bytes\", \"life_per_year\" or \"rate_mb_s\"".to_string(),
            );
        }
        if !(self.hide_under_mb.is_finite() && self.hide_under_mb >= 0.0) {
            return Err("config \"ui.hide_under_mb\" must be a finite number >= 0".to_string());
        }
        if self.ignore_processes.len() > 500 {
            return Err("config \"ui.ignore_processes\" must contain at most 500 entries".to_string());
        }
        if self.ignore_processes.iter().any(|n| n.trim().is_empty()) {
            return Err("config \"ui.ignore_processes\" entries must be non-empty strings".to_string());
        }
        if !is_hex_color(&self.bar_color) {
            return Err("config \"ui.bar_color\" must be a hex colour like \"#16A37A\"".to_string());
        }
        if !matches!(self.unit_mode.as_str(), "decimal" | "binary") {
            return Err("config \"ui.unit_mode\" must be \"decimal\" or \"binary\"".to_string());
        }
        if self.alert_cooldown_secs > 86_400 {
            return Err("config \"ui.alert_cooldown_secs\" must be between 0 and 86400".to_string());
        }
        if !(self.volume_warn_percent.is_finite()
            && self.volume_warn_percent >= 1.0
            && self.volume_warn_percent <= 100.0)
        {
            return Err("config \"ui.volume_warn_percent\" must be between 1 and 100".to_string());
        }
        Ok(())
    }

    pub fn to_json(&self) -> Json {
        let mut o = Json::obj();
        o.set("theme", Json::str(&self.theme));
        o.set("language", Json::str(&self.language));
        o.set("window_width", Json::Int(self.window_width as i64));
        o.set("window_height", Json::Int(self.window_height as i64));
        o.set("start_minimized_to_tray", Json::Bool(self.start_minimized_to_tray));
        o.set("refresh_interval_secs", Json::Int(self.refresh_interval_secs as i64));
        o.set("max_rows", Json::Int(self.max_rows as i64));
        o.set("sort_by", Json::str(&self.sort_by));
        o.set("hide_under_mb", Json::flt(self.hide_under_mb));
        let names: Vec<Json> = self.ignore_processes.iter().map(|n| Json::Str(n.clone())).collect();
        o.set("ignore_processes", Json::Arr(names));
        o.set("bar_color", Json::str(&self.bar_color));
        o.set("unit_mode", Json::str(&self.unit_mode));
        o.set("autostart", Json::Bool(self.autostart));
        o.set("alert_cooldown_secs", Json::Int(self.alert_cooldown_secs as i64));
        o.set("volume_warn_percent", Json::flt(self.volume_warn_percent));
        o
    }

    pub fn is_ignored(&self, name: &str) -> bool {
        self.ignore_processes.iter().any(|n| n.eq_ignore_ascii_case(name))
    }
}

#[derive(Clone, Debug, PartialEq)]
pub struct Config {
    /// Reference endurance budget used for wear projection (default: 600 TB, 1 TB SSD class).
    pub rated_tbw_bytes: u64,
    /// Session write volume that triggers SESSION_WRITE_VOLUME_HIGH (default: 50 GB).
    pub daily_volume_alert_bytes: u64,
    /// Sustained per-process write rate that triggers PROCESS_WRITE_RATE_HIGH (default: 50 MB/s).
    pub process_write_rate_alert_bytes_per_sec: f64,
    pub temp_warn_c: f64,
    pub temp_crit_c: f64,
    pub endurance_warn_percent: f64,
    pub endurance_crit_percent: f64,
    pub monitor_interval_secs: f64,
    pub max_processes: usize,
    /// "json", "text" or "both".
    pub report_format: String,
    /// "debug", "info", "warn" or "error".
    pub log_level: String,
    pub ui: UiConfig,
}

impl Default for Config {
    fn default() -> Self {
        Config {
            rated_tbw_bytes: 600_000_000_000_000,
            daily_volume_alert_bytes: 50_000_000_000,
            process_write_rate_alert_bytes_per_sec: 50_000_000.0,
            temp_warn_c: 70.0,
            temp_crit_c: 80.0,
            endurance_warn_percent: 80.0,
            endurance_crit_percent: 95.0,
            monitor_interval_secs: 2.0,
            max_processes: 15,
            report_format: "both".to_string(),
            log_level: "info".to_string(),
            ui: UiConfig::default(),
        }
    }
}

impl Config {
    pub fn from_json(v: &Json) -> Result<Config, String> {
        let items = match v {
            Json::Obj(items) => items,
            _ => return Err("config root must be a JSON object".to_string()),
        };
        let mut cfg = Config::default();
        for (key, val) in items {
            match key.as_str() {
                "rated_tbw_bytes" => cfg.rated_tbw_bytes = req_u64(key, val)?,
                "daily_volume_alert_bytes" => cfg.daily_volume_alert_bytes = req_u64(key, val)?,
                "process_write_rate_alert_bytes_per_sec" => {
                    cfg.process_write_rate_alert_bytes_per_sec = req_f64(key, val)?
                }
                "temp_warn_c" => cfg.temp_warn_c = req_f64(key, val)?,
                "temp_crit_c" => cfg.temp_crit_c = req_f64(key, val)?,
                "endurance_warn_percent" => cfg.endurance_warn_percent = req_f64(key, val)?,
                "endurance_crit_percent" => cfg.endurance_crit_percent = req_f64(key, val)?,
                "monitor_interval_secs" => cfg.monitor_interval_secs = req_f64(key, val)?,
                "max_processes" => {
                    let raw = req_u64(key, val)?;
                    if raw == 0 || raw > 1000 {
                        return Err("config \"max_processes\" must be between 1 and 1000".to_string());
                    }
                    cfg.max_processes = raw as usize;
                }
                "report_format" => {
                    cfg.report_format = req_string(key, val)?.to_string();
                }
                "log_level" => {
                    cfg.log_level = req_string(key, val)?.to_string();
                }
                "ui" => cfg.ui = UiConfig::from_json(val)?,
                other => return Err(format!("unknown config key \"{}\"", other)),
            }
        }
        cfg.validate()?;
        Ok(cfg)
    }

    pub fn validate(&self) -> Result<(), String> {
        if self.rated_tbw_bytes == 0 {
            return Err("config \"rated_tbw_bytes\" must be > 0".to_string());
        }
        if self.daily_volume_alert_bytes == 0 {
            return Err("config \"daily_volume_alert_bytes\" must be > 0".to_string());
        }
        if !(self.process_write_rate_alert_bytes_per_sec > 0.0) {
            return Err("config \"process_write_rate_alert_bytes_per_sec\" must be > 0".to_string());
        }
        if !(self.temp_warn_c > 0.0 && self.temp_warn_c < self.temp_crit_c) {
            return Err("config temperatures must satisfy 0 < temp_warn_c < temp_crit_c".to_string());
        }
        if !(self.endurance_warn_percent > 0.0
            && self.endurance_warn_percent < self.endurance_crit_percent
            && self.endurance_crit_percent <= 200.0)
        {
            return Err(
                "config endurance thresholds must satisfy 0 < endurance_warn_percent < endurance_crit_percent <= 200"
                    .to_string(),
            );
        }
        if !(self.monitor_interval_secs >= 0.2 && self.monitor_interval_secs <= 3600.0) {
            return Err("config \"monitor_interval_secs\" must be between 0.2 and 3600".to_string());
        }
        if !matches!(self.report_format.as_str(), "json" | "text" | "both") {
            return Err("config \"report_format\" must be \"json\", \"text\" or \"both\"".to_string());
        }
        if !matches!(self.log_level.as_str(), "debug" | "info" | "warn" | "error") {
            return Err("config \"log_level\" must be \"debug\", \"info\", \"warn\" or \"error\"".to_string());
        }
        self.ui.validate()?;
        Ok(())
    }

    fn base_json(&self) -> Json {
        let mut o = Json::obj();
        o.set("rated_tbw_bytes", Json::Int(self.rated_tbw_bytes as i64));
        o.set("daily_volume_alert_bytes", Json::Int(self.daily_volume_alert_bytes as i64));
        o.set(
            "process_write_rate_alert_bytes_per_sec",
            Json::flt(self.process_write_rate_alert_bytes_per_sec),
        );
        o.set("temp_warn_c", Json::flt(self.temp_warn_c));
        o.set("temp_crit_c", Json::flt(self.temp_crit_c));
        o.set("endurance_warn_percent", Json::flt(self.endurance_warn_percent));
        o.set("endurance_crit_percent", Json::flt(self.endurance_crit_percent));
        o.set("monitor_interval_secs", Json::flt(self.monitor_interval_secs));
        o.set("max_processes", Json::Int(self.max_processes as i64));
        o.set("report_format", Json::str(&self.report_format));
        o.set("log_level", Json::str(&self.log_level));
        o
    }

    /// Full config including the `"ui"` block (written to config.json).
    pub fn to_json(&self) -> Json {
        let mut o = self.base_json();
        o.set("ui", self.ui.to_json());
        o
    }

    /// Config as embedded in scan/monitor JSON reports. The `"ui"` block is
    /// deliberately omitted so the scan JSON schema stays unchanged.
    pub fn to_report_json(&self) -> Json {
        self.base_json()
    }

    /// Loads the config file. If it does not exist, writes the default config
    /// and returns `(default, true)`. Returns `(config, false)` when loaded.
    pub fn load_or_create(path: &Path) -> Result<(Config, bool), String> {
        match std::fs::read_to_string(path) {
            Ok(text) => {
                let v = Json::parse(&text)
                    .map_err(|e| format!("config parse error in {}: {}", path.display(), e))?;
                let cfg = Config::from_json(&v)
                    .map_err(|e| format!("config error in {}: {}", path.display(), e))?;
                Ok((cfg, false))
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                let cfg = Config::default();
                write_config(path, &cfg)?;
                Ok((cfg, true))
            }
            Err(e) => Err(format!("cannot read config {}: {}", path.display(), e)),
        }
    }
}

/// Writes the full config (including `"ui"`) as pretty JSON.
pub fn write_config(path: &Path, cfg: &Config) -> Result<(), String> {
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent)
            .map_err(|e| format!("cannot create config directory {}: {}", parent.display(), e))?;
    }
    std::fs::write(path, cfg.to_json().to_pretty())
        .map_err(|e| format!("cannot write config {}: {}", path.display(), e))
}

fn is_hex_color(s: &str) -> bool {
    s.len() == 7 && s.starts_with('#') && s[1..].chars().all(|c| c.is_ascii_hexdigit())
}

fn req_u64(key: &str, v: &Json) -> Result<u64, String> {
    match v.as_i64() {
        Some(i) if i >= 0 => Ok(i as u64),
        _ => Err(format!("config \"{}\" must be a non-negative integer", key)),
    }
}

fn req_u32(key: &str, v: &Json) -> Result<u32, String> {
    match v.as_i64() {
        Some(i) if i >= 0 && i <= u32::MAX as i64 => Ok(i as u32),
        _ => Err(format!("config \"{}\" must be a non-negative integer", key)),
    }
}

fn req_f64(key: &str, v: &Json) -> Result<f64, String> {
    match v.as_f64() {
        Some(f) if f.is_finite() => Ok(f),
        _ => Err(format!("config \"{}\" must be a finite number", key)),
    }
}

fn req_string<'a>(key: &str, v: &'a Json) -> Result<&'a str, String> {
    v.as_str()
        .ok_or_else(|| format!("config \"{}\" must be a string", key))
}

fn req_bool(key: &str, v: &Json) -> Result<bool, String> {
    match v {
        Json::Bool(b) => Ok(*b),
        _ => Err(format!("config \"{}\" must be a boolean", key)),
    }
}

fn req_string_list(key: &str, v: &Json) -> Result<Vec<String>, String> {
    match v {
        Json::Arr(items) => {
            let mut out = Vec::with_capacity(items.len());
            for item in items {
                match item.as_str() {
                    Some(s) => out.push(s.to_string()),
                    None => return Err(format!("config \"{}\" must be an array of strings", key)),
                }
            }
            Ok(out)
        }
        _ => Err(format!("config \"{}\" must be an array of strings", key)),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn default_roundtrip() {
        let cfg = Config::default();
        let json = cfg.to_json();
        assert_eq!(Config::from_json(&json).expect("valid"), cfg);
        assert_eq!(json.get("rated_tbw_bytes").and_then(|v| v.as_i64()), Some(600_000_000_000_000));
        let ui = json.get("ui").expect("ui block");
        assert_eq!(ui.get("theme").and_then(|v| v.as_str()), Some("light"));
        assert_eq!(ui.get("language").and_then(|v| v.as_str()), Some("de"));
        assert_eq!(ui.get("window_width").and_then(|v| v.as_i64()), Some(920));
        assert_eq!(ui.get("window_height").and_then(|v| v.as_i64()), Some(700));
        assert_eq!(ui.get("refresh_interval_secs").and_then(|v| v.as_i64()), Some(5));
        assert_eq!(ui.get("max_rows").and_then(|v| v.as_i64()), Some(15));
        assert_eq!(ui.get("sort_by").and_then(|v| v.as_str()), Some("written_bytes"));
        assert_eq!(ui.get("bar_color").and_then(|v| v.as_str()), Some("#16A37A"));
        assert_eq!(ui.get("unit_mode").and_then(|v| v.as_str()), Some("decimal"));
        assert_eq!(ui.get("alert_cooldown_secs").and_then(|v| v.as_i64()), Some(300));
        assert_eq!(ui.get("autostart").and_then(|v| match v { Json::Bool(b) => Some(*b), _ => None }), Some(false));
    }

    #[test]
    fn partial_config_uses_defaults_for_missing_keys() {
        let v = Json::parse(r#"{"max_processes": 5, "log_level": "debug"}"#).unwrap();
        let cfg = Config::from_json(&v).unwrap();
        assert_eq!(cfg.max_processes, 5);
        assert_eq!(cfg.log_level, "debug");
        assert_eq!(cfg.temp_warn_c, 70.0);
        // Old config without "ui" keeps working and gets default UI values.
        assert_eq!(cfg.ui, UiConfig::default());
    }

    #[test]
    fn ui_block_partial_and_full_parsing() {
        let v = Json::parse(
            r##"{"ui": {"theme": "dark", "language": "en", "window_width": 1024, "ignore_processes": ["a.exe"], "sort_by": "rate_mb_s", "bar_color": "#112233", "unit_mode": "binary", "autostart": true}}"##,
        )
        .unwrap();
        let cfg = Config::from_json(&v).unwrap();
        assert_eq!(cfg.ui.theme, "dark");
        assert_eq!(cfg.ui.language, "en");
        assert_eq!(cfg.ui.window_width, 1024);
        assert_eq!(cfg.ui.window_height, 700);
        assert_eq!(cfg.ui.ignore_processes, vec!["a.exe".to_string()]);
        assert_eq!(cfg.ui.sort_by, "rate_mb_s");
        assert_eq!(cfg.ui.bar_color, "#112233");
        assert_eq!(cfg.ui.unit_mode, "binary");
        assert!(cfg.ui.autostart);
        assert!(cfg.ui.is_ignored("A.EXE"));
        // Round trip of the full config keeps the UI values.
        let again = Config::from_json(&cfg.to_json()).unwrap();
        assert_eq!(again, cfg);
    }

    #[test]
    fn ui_block_rejects_invalid_values_and_unknown_keys() {
        for bad in [
            r#"{"ui": "dark"}"#,
            r#"{"ui": {"theme": "blue"}}"#,
            r#"{"ui": {"language": "fr"}}"#,
            r#"{"ui": {"window_width": 100}}"#,
            r#"{"ui": {"refresh_interval_secs": 0}}"#,
            r#"{"ui": {"max_rows": 0}}"#,
            r#"{"ui": {"sort_by": "name"}}"#,
            r#"{"ui": {"hide_under_mb": -1}}"#,
            r#"{"ui": {"ignore_processes": [""]}}"#,
            r#"{"ui": {"ignore_processes": "a.exe"}}"#,
            r#"{"ui": {"bar_color": "16A37A"}}"#,
            r#"{"ui": {"bar_color": "GGGGGG"}}"#,
            r#"{"ui": {"unit_mode": "metric"}}"#,
            r#"{"ui": {"autostart": "yes"}}"#,
            r#"{"ui": {"alert_cooldown_secs": 999999}}"#,
            r#"{"ui": {"volume_warn_percent": 0}}"#,
            r#"{"ui": {"unknown": 1}}"#,
        ] {
            let v = Json::parse(bad).unwrap();
            assert!(Config::from_json(&v).is_err(), "should reject {}", bad);
        }
    }

    #[test]
    fn rejects_unknown_keys_and_invalid_values() {
        let unknown = Json::parse(r#"{"does_not_exist": 1}"#).unwrap();
        assert!(Config::from_json(&unknown).unwrap_err().contains("unknown config key"));
        let bad_thresholds = Json::parse(r#"{"temp_warn_c": 90, "temp_crit_c": 80}"#).unwrap();
        assert!(Config::from_json(&bad_thresholds).is_err());
        let bad_format = Json::parse(r#"{"report_format": "xml"}"#).unwrap();
        assert!(Config::from_json(&bad_format).is_err());
        let negative = Json::parse(r#"{"rated_tbw_bytes": -1}"#).unwrap();
        assert!(Config::from_json(&negative).is_err());
        let wrong_type = Json::parse(r#"{"max_processes": "many"}"#).unwrap();
        assert!(Config::from_json(&wrong_type).is_err());
    }

    #[test]
    fn report_json_omits_ui_block() {
        let cfg = Config::default();
        let report = cfg.to_report_json();
        assert!(report.get("ui").is_none());
        assert_eq!(report.get("log_level").and_then(|v| v.as_str()), Some("info"));
        let full = cfg.to_json();
        assert!(full.get("ui").is_some());
    }

    #[test]
    fn load_or_create_writes_defaults() {
        let dir = crate::temp_path::temp_subdir("unit-test-config");
        let _ = std::fs::remove_dir_all(&dir);
        let path = dir.join("config.json");
        let (cfg, created) = Config::load_or_create(&path).expect("create");
        assert!(created);
        assert_eq!(cfg, Config::default());
        assert!(path.exists());
        let text = std::fs::read_to_string(&path).unwrap();
        assert!(text.contains("\"ui\""));
        let (cfg2, created2) = Config::load_or_create(&path).expect("reload");
        assert!(!created2);
        assert_eq!(cfg2, cfg);
        // Persist a changed UI value and reload it.
        let mut changed = cfg.clone();
        changed.ui.theme = "dark".to_string();
        write_config(&path, &changed).expect("write");
        let (cfg3, created3) = Config::load_or_create(&path).expect("reload changed");
        assert!(!created3);
        assert_eq!(cfg3.ui.theme, "dark");
        let _ = std::fs::remove_dir_all(&dir);
    }
}
