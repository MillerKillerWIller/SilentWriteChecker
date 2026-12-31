//! 7-day write history persisted as daily JSONL files.
//! Each line: {"name":"proc.exe","bytes":12345}
//! Older than 7 days are pruned on each write.

use crate::json::Json;
use crate::temp_path;
use crate::util;
use std::collections::BTreeMap;
use std::path::Path;

const KEEP_DAYS: i64 = 7;

pub struct HistoryWindow {
    /// Aggregated write bytes per process over the window.
    #[allow(dead_code)]
    pub totals: BTreeMap<String, u64>,
    /// Number of day files that contributed data.
    #[allow(dead_code)]
    pub days_with_data: u32,
    /// True if at least one day before "today" contributed.
    pub has_previous_day: bool,
}

impl HistoryWindow {
    /// Returns true when there is at least one day before today with data.
    /// Used to decide whether the "7 days" subtitle is honest.
    pub fn is_ready(&self) -> bool {
        self.has_previous_day
    }
}

/// Returns the history directory: <TEMP>/history/
pub fn history_dir() -> std::path::PathBuf {
    temp_path::temp_subdir("history")
}

/// Converts a civil date (year, month, day) to days since Unix epoch.
/// Returns None for invalid dates.
pub fn days_from_civil(year: i32, month: u32, day: u32) -> Option<i64> {
    let days_opt = days_from_civil_unchecked(year, month, day)?;
    let (y, m, d) = util::civil_from_days(days_opt);
    if y == year as i64 && m == month && d == day {
        Some(days_opt)
    } else {
        None
    }
}

fn days_from_civil_unchecked(year: i32, month: u32, day: u32) -> Option<i64> {
    // Inverse of util::civil_from_days (Howard Hinnant's algorithm).
    let y = year as i64;
    let m = month as i64;
    let d = day as i64;
    
    // Calculate day of year (doy) - matching util::civil_from_days inverse
    let mp = if m <= 2 { m + 9 } else { m - 3 };
    let doy = (153 * mp + 2) / 5 + d - 1;
    
    // Adjust year for January/February
    let y_adj = if m <= 2 { y - 1 } else { y };
    let era = if y_adj >= 0 { y_adj } else { y_adj - 399 } / 400;
    let yoe = y_adj - era * 400; // [0, 399]
    
    let doe = yoe * 365 + yoe / 4 - yoe / 100 + doy; // [0, 146096]
    Some(era * 146097 + doe - 719468)
}

/// Converts days since Unix epoch to "YYYY-MM-DD" string.
pub fn date_from_days(days: i64) -> String {
    let (y, m, d) = util::civil_from_days(days);
    format!("{:04}-{:02}-{:02}", y, m, d)
}

/// Path for a day file: <history>/writes-YYYY-MM-DD.jsonl
pub fn day_file_path(dir: &Path, date: &str) -> std::path::PathBuf {
    dir.join(format!("writes-{}.jsonl", date))
}

/// Extracts the date string from a day file name, or None if it doesn't match.
pub fn day_from_filename(name: &str) -> Option<String> {
    let prefix = "writes-";
    let suffix = ".jsonl";
    if name.len() != prefix.len() + 10 + suffix.len() {
        return None;
    }
    if !name.starts_with(prefix) || !name.ends_with(suffix) {
        return None;
    }
    let date = &name[prefix.len()..prefix.len() + 10];
    // Basic format check: YYYY-MM-DD
    if date.chars().nth(4) == Some('-') && date.chars().nth(7) == Some('-') {
        Some(date.to_string())
    } else {
        None
    }
}

/// Removes day files older than `keep_days` (default 7).
/// Returns list of removed file names.
pub fn prune_old(dir: &Path, today_date: &str, keep_days: i64) -> Result<Vec<String>, String> {
    let today_days = parse_date_days(today_date).ok_or("invalid today date")?;
    let cutoff = today_days - (keep_days - 1);
    let mut removed = Vec::new();
    let entries = std::fs::read_dir(dir).map_err(|e| format!("cannot read history dir: {}", e))?;
    for entry in entries {
        let entry = entry.map_err(|e| format!("history dir entry error: {}", e))?;
        let name = entry.file_name().to_string_lossy().to_string();
        if let Some(date) = day_from_filename(&name) {
            if let Some(file_days) = parse_date_days(&date) {
                if file_days < cutoff {
                    let path = entry.path();
                    if std::fs::remove_file(&path).is_ok() {
                        removed.push(name);
                    }
                }
            }
        }
    }
    Ok(removed)
}

fn parse_date_days(date: &str) -> Option<i64> {
    let year = date[0..4].parse::<i32>().ok()?;
    let month = date[5..7].parse::<u32>().ok()?;
    let day = date[8..10].parse::<u32>().ok()?;
    days_from_civil(year, month, day)
}

/// Loads a single day file into a map of process name -> total bytes.
/// Missing file returns empty map. Corrupt lines are skipped.
pub fn load_day(dir: &Path, date: &str) -> BTreeMap<String, u64> {
    let path = day_file_path(dir, date);
    let mut map = BTreeMap::new();
    let text = match std::fs::read_to_string(&path) {
        Ok(t) => t,
        Err(_) => return map,
    };
    for line in text.lines() {
        let line = line.trim();
        if line.is_empty() {
            continue;
        }
        if let Ok(v) = Json::parse(line) {
            if let (Some(name), Some(bytes)) = (v.get("name").and_then(|x| x.as_str()), v.get("bytes").and_then(|x| x.as_i64())) {
                if !name.is_empty() && bytes > 0 {
                    let e = map.entry(name.to_string()).or_insert(0);
                    *e = e.saturating_add(bytes as u64);
                }
            }
        }
    }
    map
}

/// Writes a day file atomically (tmp + rename). JSONL, sorted by name.
pub fn save_day(dir: &Path, date: &str, map: &BTreeMap<String, u64>) -> Result<(), String> {
    std::fs::create_dir_all(dir).map_err(|e| format!("cannot create history dir: {}", e))?;
    let path = day_file_path(dir, date);
    let tmp = path.with_extension("jsonl.tmp");
    let mut out = String::new();
    for (name, bytes) in map {
        let mut obj = Json::obj();
        obj.set("name", Json::str(name));
        obj.set("bytes", Json::Int(*bytes as i64));
        out.push_str(&obj.to_compact());
        out.push('\n');
    }
    std::fs::write(&tmp, out).map_err(|e| format!("cannot write history temp file: {}", e))?;
    std::fs::rename(&tmp, &path).map_err(|e| format!("cannot rename history file: {}", e))?;
    Ok(())
}

/// Merges deltas into today's day file. Ignores processes in `ignore` list (case-insensitive).
/// Prunes old files after writing.
pub fn record_deltas(
    dir: &Path,
    today_date: &str,
    deltas: &[(String, u64)],
    ignore: &[String],
) -> Result<(), String> {
    let mut day = load_day(dir, today_date);
    let ignore_set: std::collections::BTreeSet<_> = ignore.iter().map(|s| s.to_ascii_lowercase()).collect();
    for (name, bytes) in deltas {
        let bytes = *bytes;
        if bytes == 0 {
            continue;
        }
        if ignore_set.contains(&name.to_ascii_lowercase()) {
            continue;
        }
        let e = day.entry(name.clone()).or_insert(0);
        *e = e.saturating_add(bytes);
    }
    save_day(dir, today_date, &day)?;
    prune_old(dir, today_date, KEEP_DAYS)?;
    Ok(())
}

/// Aggregates the last `days` days (including today) into a HistoryWindow.
/// `days=7` means today + 6 previous days.
pub fn aggregate_window(dir: &Path, today_date: &str, days: i64) -> HistoryWindow {
    let today_days = parse_date_days(today_date).unwrap_or(0);
    let mut totals = BTreeMap::new();
    let mut days_with_data = 0;
    let mut has_previous_day = false;
    for i in 0..days {
        let d = today_days - i;
        if d > today_days {
            continue;
        }
        let date = date_from_days(d);
        let day_map = load_day(dir, &date);
        if !day_map.is_empty() {
            days_with_data += 1;
            if i > 0 {
                has_previous_day = true;
            }
            for (name, bytes) in day_map {
                let e = totals.entry(name).or_insert(0u64);
                *e = e.saturating_add(bytes);
            }
        }
    }
    HistoryWindow {
        totals,
        days_with_data,
        has_previous_day,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dates_parse_and_roundtrip() {
        assert_eq!(date_from_days(0), "1970-01-01");
        assert_eq!(date_from_days(1), "1970-01-02");
        assert_eq!(date_from_days(-1), "1969-12-31");
        assert_eq!(days_from_civil(2024, 2, 29), Some(19782)); // leap day
        assert_eq!(days_from_civil(2026, 12, 31), Some(20818));
        assert_eq!(date_from_days(20818), "2026-12-31");
        assert!(days_from_civil(2023, 2, 29).is_none());
    }

    #[test]
    fn record_deltas_merges_and_ignores() {
        let dir = temp_path::temp_subdir("unit-test-history");
        let _ = std::fs::remove_dir_all(&dir);
        let today = "2026-12-31";
        record_deltas(&dir, today, &[("a.exe".into(), 100), ("b.exe".into(), 50)], &[]).unwrap();
        record_deltas(&dir, today, &[("a.exe".into(), 200), ("c.exe".into(), 30)], &["b.exe".to_string()]).unwrap();
        let day = load_day(&dir, today);
        assert_eq!(day.get("a.exe"), Some(&300));
        assert_eq!(day.get("b.exe"), Some(&50)); // first write kept, second ignored
        assert_eq!(day.get("c.exe"), Some(&30));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn pruning_keeps_today_and_previous_six_days() {
        let dir = temp_path::temp_subdir("unit-test-history-prune");
        let _ = std::fs::remove_dir_all(&dir);
        let today = "2026-12-31"; // day 20818
        let today_days = 20818;
        // Write 10 day files directly (no per-call pruning): days 20809..20818.
        let mut map = BTreeMap::new();
        map.insert("x.exe".to_string(), 10u64);
        for d in (today_days - 9)..=today_days {
            save_day(&dir, &date_from_days(d), &map).unwrap();
        }
        // Cutoff = today - (KEEP_DAYS - 1) = 20812; days 20809/20810/20811 are older.
        let removed = prune_old(&dir, today, KEEP_DAYS).unwrap();
        assert_eq!(removed.len(), 3);
        let remaining: Vec<_> = std::fs::read_dir(&dir)
            .unwrap()
            .filter_map(|e| e.ok())
            .map(|e| e.file_name().to_string_lossy().to_string())
            .collect();
        assert_eq!(remaining.len(), 7); // days 20812..20818
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn aggregate_window_sums_and_flags_previous_day() {
        let dir = temp_path::temp_subdir("unit-test-history-agg");
        let _ = std::fs::remove_dir_all(&dir);
        let today = "2026-12-31";
        // Write yesterday and today
        record_deltas(&dir, "2026-12-30", &[("a.exe".into(), 100)], &[]).unwrap();
        record_deltas(&dir, today, &[("a.exe".into(), 50), ("b.exe".into(), 200)], &[]).unwrap();
        let win = aggregate_window(&dir, today, 7);
        assert_eq!(win.totals.get("a.exe"), Some(&150));
        assert_eq!(win.totals.get("b.exe"), Some(&200));
        assert!(win.has_previous_day);
        assert_eq!(win.days_with_data, 2);
        // Only today -> no previous day
        let _ = std::fs::remove_dir_all(&dir);
        record_deltas(&dir, today, &[("c.exe".into(), 10)], &[]).unwrap();
        let win2 = aggregate_window(&dir, today, 7);
        assert!(!win2.has_previous_day);
        assert_eq!(win2.days_with_data, 1);
        let _ = std::fs::remove_dir_all(&dir);
    }
}