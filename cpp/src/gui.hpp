// Native Win32 "Top writers" window (GDI, no external dependencies) plus the
// pure aggregation/formatting helpers it is built on.
#pragma once

#include "collector.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace swc::gui {

struct Aggregated {
    std::string name;
    uint64_t write_bytes = 0;
    double day_bytes = 0.0;
    uint32_t processes = 0;
};

struct TopRow {
    std::string name;
    uint64_t write_bytes = 0;
    double day_bytes = 0.0;
    uint32_t processes = 0;
    std::string life;
};

// Current time as Windows FILETIME (100 ns ticks since 1601-01-01 UTC).
uint64_t now_filetime();

// Sums write_bytes/day_bytes of entries with the same name and sorts by
// write_bytes descending (name ascending on ties).
std::vector<Aggregated> aggregate_processes(const std::vector<std::tuple<std::string, uint64_t, double>>& entries);

// Uses each process's age (now - creation time) to turn writes since process
// start into a per-day pace. Samples without a creation time fall back to a
// one-day age (i.e. day_bytes == write_bytes).
std::vector<Aggregated> aggregate_snapshot(const std::vector<collector::ProcessWrite>& samples, uint64_t now_ft);

// Projected share of the rated endurance used per year, in percent.
// Returns nullopt for a zero rating or invalid input.
std::optional<double> ssd_percent_per_year(double day_bytes, uint64_t rated_tbw_bytes);

// "<0.1%" is shown as "under 0.1%"; values below 1% are floored to one decimal
// so they never round up to 1.0%; 1-10% one decimal; above that whole percent.
std::string format_ssd_life(const std::optional<double>& percent_per_year);

// Decimal units with one decimal place ("105.2 GB", "954.1 MB", "999 B").
std::string format_written(uint64_t bytes);

// Truncates to at most max_chars Unicode code points, appending "..." when cut.
std::string truncate_name(const std::string& name, size_t max_chars);

std::vector<TopRow> rows_from_snapshot(const std::vector<collector::ProcessWrite>& samples, uint64_t rated_tbw_bytes,
                                       uint64_t now_ft, size_t limit);

// Runs the modal-less top-level window; returns the process exit code.
int run_gui();

} // namespace swc::gui
