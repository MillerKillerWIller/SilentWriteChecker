//! Wear model inspired by WearWarden: a 1 TB SSD is rated for 600 TB of
//! writes; daily writes are projected to "percent of rated endurance per year"
//! and classified as fine (<1 %/yr), worth_fixing (1-10 %/yr) or urgent (>10 %/yr).

#[derive(Clone, Debug)]
pub struct WearInfo {
    pub rated_tbw_bytes: u64,
    pub lifetime_writes_bytes: Option<u64>,
    pub endurance_used_percent: Option<f64>,
    pub drive_percentage_used: Option<f64>,
    pub lifetime_avg_bytes_per_day: Option<f64>,
    pub projection_basis: &'static str,
    pub projected_bytes_per_day: Option<f64>,
    pub percent_per_year: Option<f64>,
    pub share_a_year: String,
    pub class: &'static str,
}

impl WearInfo {
    pub fn not_evaluated(rated_tbw_bytes: u64) -> WearInfo {
        WearInfo {
            rated_tbw_bytes,
            lifetime_writes_bytes: None,
            endurance_used_percent: None,
            drive_percentage_used: None,
            lifetime_avg_bytes_per_day: None,
            projection_basis: "none",
            projected_bytes_per_day: None,
            percent_per_year: None,
            share_a_year: "n/a".to_string(),
            class: "unknown",
        }
    }
}

/// Percent of rated endurance consumed per year by a given daily write volume.
pub fn percent_per_year(day_bytes: f64, rated_tbw_bytes: u64) -> f64 {
    day_bytes * 365.0 * 100.0 / rated_tbw_bytes as f64
}

pub fn classify(percent_per_year: f64) -> &'static str {
    if percent_per_year < 1.0 {
        "fine"
    } else if percent_per_year <= 10.0 {
        "worth_fixing"
    } else {
        "urgent"
    }
}

/// Compact display string in the spirit of WearWarden's `share_a_year`.
pub fn share_a_year(p: f64) -> String {
    if !p.is_finite() || p < 0.0 {
        return "n/a".to_string();
    }
    if p < 0.1 {
        return "<0.1%".to_string();
    }
    if p < 1.0 {
        // one decimal, floored so values below 1 % never display as 1.0 %
        let floored = (p * 10.0).floor() / 10.0;
        return format!("{:.1}%", floored);
    }
    if p < 100.0 {
        return format!("{:.0}%", p);
    }
    "over 100%".to_string()
}

/// Evaluates wear for one disk.
///
/// * `observed_rate_bps` - Some(rate) only when a real measurement interval
///   exists (monitor sample 2+); None means "no measured interval yet".
pub fn evaluate(
    is_ssd: Option<bool>,
    rated_tbw_bytes: u64,
    lifetime_writes_bytes: Option<u64>,
    percentage_used: Option<f64>,
    power_on_hours: Option<u64>,
    observed_rate_bps: Option<f64>,
) -> WearInfo {
    let endurance_used_percent = lifetime_writes_bytes
        .map(|w| w as f64 * 100.0 / rated_tbw_bytes as f64);
    let lifetime_avg_bytes_per_day = match (lifetime_writes_bytes, power_on_hours) {
        (Some(w), Some(h)) if h > 0 => Some(w as f64 * 24.0 / h as f64),
        _ => None,
    };

    let mut info = WearInfo {
        rated_tbw_bytes,
        lifetime_writes_bytes,
        endurance_used_percent,
        drive_percentage_used: percentage_used,
        lifetime_avg_bytes_per_day,
        projection_basis: "none",
        projected_bytes_per_day: None,
        percent_per_year: None,
        share_a_year: "n/a".to_string(),
        class: "unknown",
    };

    if is_ssd == Some(false) {
        info.projection_basis = "not_applicable";
        return info;
    }

    let (basis, projected) = match observed_rate_bps {
        Some(rate) => ("observed_session_rate", Some(rate.max(0.0) * 86_400.0)),
        None => ("lifetime_average", lifetime_avg_bytes_per_day),
    };
    if let Some(day) = projected {
        let p = percent_per_year(day, rated_tbw_bytes);
        info.projection_basis = basis;
        info.projected_bytes_per_day = Some(day);
        info.percent_per_year = Some(p);
        info.class = classify(p);
        info.share_a_year = share_a_year(p);
    }
    info
}

#[cfg(test)]
mod tests {
    use super::*;

    const RATED: u64 = 600_000_000_000_000;
    const GB: f64 = 1_000_000_000.0;

    #[test]
    fn wearwarden_reference_classes() {
        // 16 GB/day Fine, 17 GB/day WorthFixing, 164 GB/day WorthFixing, 165 GB/day Urgent
        assert_eq!(classify(percent_per_year(16.0 * GB, RATED)), "fine");
        assert_eq!(classify(percent_per_year(17.0 * GB, RATED)), "worth_fixing");
        assert_eq!(classify(percent_per_year(164.0 * GB, RATED)), "worth_fixing");
        assert_eq!(classify(percent_per_year(165.0 * GB, RATED)), "urgent");
    }

    #[test]
    fn share_a_year_formatting() {
        assert_eq!(share_a_year(0.05), "<0.1%");
        assert_eq!(share_a_year(0.12), "0.1%");
        assert_eq!(share_a_year(0.973), "0.9%");
        assert_eq!(share_a_year(1.034), "1%");
        assert_eq!(share_a_year(9.977), "10%");
        assert_eq!(share_a_year(120.0), "over 100%");
        assert_eq!(share_a_year(f64::NAN), "n/a");
    }

    #[test]
    fn observed_rate_projection_wins() {
        let w = evaluate(Some(true), RATED, Some(72_467_959_808_000), Some(34.0), Some(1000), Some(17.0 * GB / 86_400.0));
        assert_eq!(w.projection_basis, "observed_session_rate");
        assert_eq!(w.class, "worth_fixing");
        let day = w.projected_bytes_per_day.unwrap();
        assert!((day - 17.0 * GB).abs() < 1.0, "projected day = {}", day);
    }

    #[test]
    fn scan_falls_back_to_lifetime_average_and_hdd_is_not_applicable() {
        let w = evaluate(Some(true), RATED, Some(600_000_000_000_000), Some(100.0), Some(1000), None);
        // 600 TB over 1000 hours -> 14.4 TB/day -> 876 %/yr -> urgent
        assert_eq!(w.projection_basis, "lifetime_average");
        assert_eq!(w.class, "urgent");
        assert!((w.endurance_used_percent.unwrap() - 100.0).abs() < 1e-9);

        let hdd = evaluate(Some(false), RATED, None, None, None, None);
        assert_eq!(hdd.class, "unknown");
        assert_eq!(hdd.projection_basis, "not_applicable");

        let no_data = evaluate(Some(true), RATED, None, None, None, None);
        assert_eq!(no_data.projection_basis, "none");
        assert_eq!(no_data.class, "unknown");
        assert_eq!(no_data.share_a_year, "n/a");
    }
}
