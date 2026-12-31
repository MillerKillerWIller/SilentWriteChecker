#include "rolling.hpp"

#include <algorithm>

namespace swc::rolling {

namespace {

constexpr double kShortWindowSecs = 60.0;
constexpr double kLongWindowSecs = 300.0;

uint64_t sum_deltas(const std::vector<std::pair<double, uint64_t>>& events, double now, double window_secs) {
    double cutoff = now - window_secs;
    uint64_t sum = 0;
    for (const auto& ev : events) {
        if (ev.first > cutoff) {
            sum += ev.second;
        }
    }
    return sum;
}

double span_secs(const std::vector<std::pair<double, uint64_t>>& events, double now) {
    if (events.empty()) {
        return 0.0;
    }
    double span = now - events.front().first;
    return span > 0.0 ? span : 0.0;
}

} // namespace

void RollingWindow::reset() {
    prev_totals_.clear();
    events_.clear();
}

std::vector<std::pair<std::string, uint64_t>> RollingWindow::observe(
    double now_secs, const std::vector<std::pair<std::string, uint64_t>>& totals) {
    std::vector<std::pair<std::string, uint64_t>> deltas;
    for (const auto& entry : totals) {
        const std::string& name = entry.first;
        uint64_t total = entry.second;
        uint64_t prev = 0;
        auto it = prev_totals_.find(name);
        if (it != prev_totals_.end()) {
            prev = it->second;
        }
        uint64_t delta = total > prev ? total - prev : 0; // saturating_sub
        if (delta > 0) {
            events_[name].push_back({now_secs, delta});
            deltas.push_back({name, delta});
        }
        prev_totals_[name] = total;
    }
    // Drop processes that are no longer present in the snapshot.
    for (auto it = prev_totals_.begin(); it != prev_totals_.end();) {
        bool present = false;
        for (const auto& entry : totals) {
            if (entry.first == it->first) {
                present = true;
                break;
            }
        }
        if (!present) {
            it = prev_totals_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = events_.begin(); it != events_.end();) {
        if (prev_totals_.find(it->first) == prev_totals_.end()) {
            it = events_.erase(it);
        } else {
            ++it;
        }
    }
    // Prune events older than the long window.
    double cutoff = now_secs - kLongWindowSecs;
    for (auto& ev : events_) {
        auto& events = ev.second;
        events.erase(std::remove_if(events.begin(), events.end(),
                                    [cutoff](const std::pair<double, uint64_t>& e) { return e.first <= cutoff; }),
                     events.end());
    }
    return deltas;
}

std::vector<RollingStat> RollingWindow::stats(double now_secs) const {
    std::vector<RollingStat> out;
    out.reserve(events_.size());
    for (const auto& ev : events_) {
        uint64_t delta_60 = sum_deltas(ev.second, now_secs, kShortWindowSecs);
        uint64_t delta_300 = sum_deltas(ev.second, now_secs, kLongWindowSecs);
        RollingStat stat;
        stat.name = ev.first;
        stat.delta_60 = delta_60;
        stat.delta_300 = delta_300;
        stat.rate_60 = static_cast<double>(delta_60) / kShortWindowSecs;
        stat.rate_300 = static_cast<double>(delta_300) / kLongWindowSecs;
        out.push_back(std::move(stat));
    }
    // Stable sort keeps name order for equal rates (matches Rust BTreeMap + sort_by).
    std::stable_sort(out.begin(), out.end(),
                     [](const RollingStat& a, const RollingStat& b) { return a.rate_300 > b.rate_300; });
    return out;
}

std::vector<RollingStat> RollingWindow::sustained_over(double now_secs, double threshold_bps,
                                                       double min_span_secs) const {
    std::vector<RollingStat> out;
    for (const auto& ev : events_) {
        if (span_secs(ev.second, now_secs) < min_span_secs) {
            continue;
        }
        uint64_t delta_60 = sum_deltas(ev.second, now_secs, kShortWindowSecs);
        uint64_t delta_300 = sum_deltas(ev.second, now_secs, kLongWindowSecs);
        double rate_60 = static_cast<double>(delta_60) / kShortWindowSecs;
        double rate_300 = static_cast<double>(delta_300) / kLongWindowSecs;
        if (rate_60 >= threshold_bps && rate_300 >= threshold_bps) {
            RollingStat stat;
            stat.name = ev.first;
            stat.delta_60 = delta_60;
            stat.delta_300 = delta_300;
            stat.rate_60 = rate_60;
            stat.rate_300 = rate_300;
            out.push_back(std::move(stat));
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const RollingStat& a, const RollingStat& b) { return a.rate_300 > b.rate_300; });
    return out;
}

} // namespace swc::rolling