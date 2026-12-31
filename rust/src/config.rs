//! Configuration model: JSON file at `<TEMP>\config.json`, created with
//! defaults on first run, validated strictly (unknown keys are errors).

use crate::json::Json;
use std::path::Path;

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
        Ok(())
    }

    pub fn to_json(&self) -> Json {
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
                if let Some(parent) = path.parent() {
                    std::fs::create_dir_all(parent)
                        .map_err(|e| format!("cannot create config directory {}: {}", parent.display(), e))?;
                }
                std::fs::write(path, cfg.to_json().to_pretty())
                    .map_err(|e| format!("cannot write default config {}: {}", path.display(), e))?;
                Ok((cfg, true))
            }
            Err(e) => Err(format!("cannot read config {}: {}", path.display(), e)),
        }
    }
}

fn req_u64(key: &str, v: &Json) -> Result<u64, String> {
    match v.as_i64() {
        Some(i) if i >= 0 => Ok(i as u64),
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

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn default_roundtrip() {
        let cfg = Config::default();
        let json = cfg.to_json();
        assert_eq!(Config::from_json(&json).expect("valid"), cfg);
        assert_eq!(json.get("rated_tbw_bytes").and_then(|v| v.as_i64()), Some(600_000_000_000_000));
    }

    #[test]
    fn partial_config_uses_defaults_for_missing_keys() {
        let v = Json::parse(r#"{"max_processes": 5, "log_level": "debug"}"#).unwrap();
        let cfg = Config::from_json(&v).unwrap();
        assert_eq!(cfg.max_processes, 5);
        assert_eq!(cfg.log_level, "debug");
        assert_eq!(cfg.temp_warn_c, 70.0);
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
    fn load_or_create_writes_defaults() {
        let dir = crate::temp_path::temp_subdir("unit-test-config");
        let _ = std::fs::remove_dir_all(&dir);
        let path = dir.join("config.json");
        let (cfg, created) = Config::load_or_create(&path).expect("create");
        assert!(created);
        assert_eq!(cfg, Config::default());
        assert!(path.exists());
        let (cfg2, created2) = Config::load_or_create(&path).expect("reload");
        assert!(!created2);
        assert_eq!(cfg2, cfg);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
