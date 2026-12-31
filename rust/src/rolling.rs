//! Rolling window statistics for sustained write-rate detection.
//! Maintains two windows: 60 seconds (short) and 5 minutes (long).
//! Rates are full-window averages: `rate = delta_bytes / window_secs`.

use std::collections::BTreeMap;

const SHORT_WINDOW_SECS: f64 = 60.0;
const LONG_WINDOW_SECS: f64 = 300.0;

#[derive(Clone, Debug, PartialEq)]
pub struct RollingStat {
    pub name: String,
    pub delta_60: u64,
    pub delta_300: u64,
    pub rate_60: f64,
    pub rate_300: f64,
}

struct ProcessEvents {
    events: Vec<(f64, u64)>, // (timestamp_secs, delta_bytes), sorted by ts
}

impl ProcessEvents {
    fn new() -> Self {
        ProcessEvents { events: Vec::new() }
    }

    fn add(&mut self, ts: f64, delta: u64) {
        if delta > 0 {
            self.events.push((ts, delta));
        }
    }

    fn prune(&mut self, now: f64) {
        let cutoff = now - LONG_WINDOW_SECS;
        self.events.retain(|(ts, _)| *ts > cutoff);
    }

    fn deltas(&self, now: f64, window_secs: f64) -> u64 {
        let cutoff = now - window_secs;
        self.events.iter().filter(|(ts, _)| *ts > cutoff).map(|(_, d)| *d).sum()
    }

    fn span_secs(&self, now: f64) -> f64 {
        self.events
            .first()
            .map(|(first_ts, _)| (now - *first_ts).max(0.0))
            .unwrap_or(0.0)
    }
}

/// Rolling window tracker for multiple processes.
#[derive(Default)]
pub struct RollingWindow {
    prev_totals: BTreeMap<String, u64>,
    events: BTreeMap<String, ProcessEvents>,
}

impl RollingWindow {
    pub fn new() -> Self {
        RollingWindow::default()
    }

    pub fn reset(&mut self) {
        self.prev_totals.clear();
        self.events.clear();
    }

    /// Observes a new sample of (name, total_write_bytes) at `now_secs`.
    /// Returns per-process delta since last sample for each process that changed.
    pub fn observe(&mut self, now_secs: f64, totals: &[(String, u64)]) -> Vec<(String, u64)> {
        let mut deltas = Vec::new();
        for (name, total) in totals {
            let prev = self.prev_totals.get(name).copied().unwrap_or(0);
            let delta = total.saturating_sub(prev);
            if delta > 0 {
                self.events.entry(name.clone()).or_insert_with(ProcessEvents::new).add(now_secs, delta);
                deltas.push((name.clone(), delta));
            }
            self.prev_totals.insert(name.clone(), *total);
        }
        // Drop processes that are no longer present in the snapshot.
        self.prev_totals.retain(|name, _| totals.iter().any(|(n, _)| n == name));
        self.events.retain(|name, _| self.prev_totals.contains_key(name));
        // Prune events older than the long window.
        for ev in self.events.values_mut() {
            ev.prune(now_secs);
        }
        deltas
    }

    /// Returns stats for all tracked processes at `now_secs`, sorted by rate_300 desc.
    pub fn stats(&self, now_secs: f64) -> Vec<RollingStat> {
        let mut out = Vec::new();
        for (name, ev) in &self.events {
            let delta_60 = ev.deltas(now_secs, SHORT_WINDOW_SECS);
            let delta_300 = ev.deltas(now_secs, LONG_WINDOW_SECS);
            out.push(RollingStat {
                name: name.clone(),
                delta_60,
                delta_300,
                rate_60: delta_60 as f64 / SHORT_WINDOW_SECS,
                rate_300: delta_300 as f64 / LONG_WINDOW_SECS,
            });
        }
        out.sort_by(|a, b| b.rate_300.partial_cmp(&a.rate_300).unwrap_or(std::cmp::Ordering::Equal));
        out
    }

    /// Returns processes whose 1-min AND 5-min average rates both exceed
    /// `threshold_bps` and whose observed span is at least `min_span_secs`.
    pub fn sustained_over(
        &self,
        now_secs: f64,
        threshold_bps: f64,
        min_span_secs: f64,
    ) -> Vec<RollingStat> {
        let mut out = Vec::new();
        for (name, ev) in &self.events {
            if ev.span_secs(now_secs) < min_span_secs {
                continue;
            }
            let delta_60 = ev.deltas(now_secs, SHORT_WINDOW_SECS);
            let delta_300 = ev.deltas(now_secs, LONG_WINDOW_SECS);
            let rate_60 = delta_60 as f64 / SHORT_WINDOW_SECS;
            let rate_300 = delta_300 as f64 / LONG_WINDOW_SECS;
            if rate_60 >= threshold_bps && rate_300 >= threshold_bps {
                out.push(RollingStat {
                    name: name.clone(),
                    delta_60,
                    delta_300,
                    rate_60,
                    rate_300,
                });
            }
        }
        out.sort_by(|a, b| b.rate_300.partial_cmp(&a.rate_300).unwrap_or(std::cmp::Ordering::Equal));
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn first_observe_records_delta_and_resets_prev() {
        let mut rw = RollingWindow::new();
        let d = rw.observe(1000.0, &[("a.exe".into(), 100), ("b.exe".into(), 50)]);
        assert_eq!(d, vec![("a.exe".into(), 100), ("b.exe".into(), 50)]);
        let d2 = rw.observe(1010.0, &[("a.exe".into(), 110), ("b.exe".into(), 55)]);
        assert_eq!(d2, vec![("a.exe".into(), 10), ("b.exe".into(), 5)]);
    }

    #[test]
    fn windows_split_short_and_long() {
        let mut rw = RollingWindow::new();
        rw.observe(1000.0, &[("a.exe".into(), 100)]); // baseline +100 at t=1000
        rw.observe(1030.0, &[("a.exe".into(), 200)]); // +100 at t=1030
        rw.observe(1060.0, &[("a.exe".into(), 350)]); // +150 at t=1060
        let stats = rw.stats(1060.0);
        let a = stats.iter().find(|s| s.name == "a.exe").unwrap();
        // 60s window (ts > 1000): events at 1030 (+100) and 1060 (+150) = 250 / 60 = 4.167
        // 300s window (ts > 760): all events = 350 / 300 = 1.167
        assert!((a.rate_60 - 250.0 / 60.0).abs() < 1e-6, "rate_60={}", a.rate_60);
        assert!((a.rate_300 - 350.0 / 300.0).abs() < 1e-6, "rate_300={}", a.rate_300);
    }

    #[test]
    fn sustained_requires_both_windows_and_min_span() {
        let mut rw = RollingWindow::new();
        // Short burst of 10 KB, then idle: 5-min rate far below threshold.
        rw.observe(1000.0, &[("a.exe".into(), 10000)]);
        rw.observe(1010.0, &[("a.exe".into(), 10000)]);
        let sustained = rw.sustained_over(1010.0, 1000.0, 5.0);
        assert!(sustained.is_empty(), "short burst must not be sustained");

        // Sustained: 5000 bytes every 10 s for 7 samples (60 s span).
        // rate_60 = 30000/60 = 500, rate_300 = 35000/300 = 116.7 (threshold 100).
        let mut rw2 = RollingWindow::new();
        let mut total = 0u64;
        for i in 0..7 {
            total += 5000;
            rw2.observe(1000.0 + i as f64 * 10.0, &[("a.exe".into(), total)]);
        }
        let sustained = rw2.sustained_over(1060.0, 100.0, 55.0);
        assert!(!sustained.is_empty());
        assert_eq!(sustained[0].name, "a.exe");
        assert!(sustained[0].rate_60 >= 100.0);
        assert!(sustained[0].rate_300 >= 100.0);
    }

    #[test]
    fn vanished_processes_removed_from_prev_and_events() {
        let mut rw = RollingWindow::new();
        rw.observe(1000.0, &[("a.exe".into(), 100), ("b.exe".into(), 50)]);
        rw.observe(1010.0, &[("a.exe".into(), 110)]); // b.exe gone
        let stats = rw.stats(1010.0);
        assert_eq!(stats.len(), 1);
        assert_eq!(stats[0].name, "a.exe");
    }
}
