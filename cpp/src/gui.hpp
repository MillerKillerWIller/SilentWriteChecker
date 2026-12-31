// Native Win32 "Top writers" window (GDI, no external dependencies) plus the
// pure aggregation/formatting helpers it is built on.
#pragma once

#include "collector.hpp"
#include "config.hpp"
#include "history.hpp"
#include "rolling.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace swc::gui {

enum class SortBy { WrittenBytes, LifePerYear, RateMbS };
SortBy sort_by_from_str(const std::string& s);

struct Aggregated {
    std::string name;
    uint64_t write_bytes = 0;
    double day_bytes = 0.0;
    double rate_bps = 0.0;
    uint32_t processes = 0;
    std::optional<std::string> exe_path;
};

struct TopRow {
    std::string name;
    uint64_t write_bytes = 0;
    double day_bytes = 0.0;
    double rate_bps = 0.0;
    uint32_t processes = 0;
    std::string life;
    std::optional<std::string> exe_path;
};

// Current time as Windows FILETIME (100 ns ticks since 1601-01-01 UTC).
uint64_t now_filetime();

// Sums write_bytes/day_bytes/rate_bps of entries with the same name, then
// sorts according to sort_by (name ascending on ties).
std::vector<Aggregated> aggregate_processes(
    const std::vector<std::tuple<std::string, uint64_t, double, double, std::optional<std::string>>>& entries,
    SortBy sort_by);

// Uses each process's age (now - creation time) to turn writes since process
// start into a per-day pace. Samples without a creation time fall back to a
// one-day age (i.e. day_bytes == write_bytes). rate_bps comes from the
// rolling window's rate_60 map (0.0 when not tracked).
std::vector<Aggregated> aggregate_snapshot(const std::vector<collector::ProcessWrite>& samples, uint64_t now_ft,
                                           const rolling::RollingWindow& rolling, double now_secs);

// Projected share of the rated endurance used per year, in percent.
// Returns nullopt for a zero rating or invalid input.
std::optional<double> ssd_percent_per_year(double day_bytes, uint64_t rated_tbw_bytes);

// "<0.1%" is shown as "under 0.1%"; values below 1% are floored to one decimal
// so they never round up to 1.0%; 1-10% one decimal; above that whole percent.
std::string format_ssd_life(const std::optional<double>& percent_per_year);

// Decimal (KB/MB/GB/TB) or binary (KiB/MiB/GiB/TiB) units with one decimal
// place ("105.2 GB" / "98.1 GiB", "999 B").
std::string format_written(uint64_t bytes, const std::string& unit_mode);

// Decimal or binary bytes-per-second ("45.2 MB/s" / "43.1 MiB/s", "0 B/s").
std::string format_rate(double bps, const std::string& unit_mode);

// Truncates to at most max_chars UTF-8 code points, appending "..." when cut.
std::string truncate_name(const std::string& name, size_t max_chars);

// Builds display rows: filters by hide_under_mb, takes limit, sorts by sort_by.
std::vector<TopRow> rows_from_snapshot(const std::vector<collector::ProcessWrite>& samples, uint64_t rated_tbw_bytes,
                                       uint64_t now_ft, const rolling::RollingWindow& rolling, double now_secs,
                                       size_t limit, double hide_under_mb, SortBy sort_by);

// Runs the top-level window; returns the process exit code.
int run_gui();

} // namespace swc::gui