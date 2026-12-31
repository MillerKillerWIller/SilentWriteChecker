// 7-day write history persisted as daily JSONL files.
// Each line: {"name":"proc.exe","bytes":12345}
// Older than 7 days are pruned on each write.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace swc::history {

extern const int64_t KEEP_DAYS;

struct HistoryWindow {
    // Aggregated write bytes per process over the window.
    std::map<std::string, uint64_t> totals;
    // Number of day files that contributed data.
    uint32_t days_with_data = 0;
    // True if at least one day before "today" contributed.
    bool has_previous_day = false;

    // Returns true when there is at least one day before today with data.
    // Used to decide whether the "7 days" subtitle is honest.
    bool is_ready() const { return has_previous_day; }
};

// Returns the history directory: <TEMP>/history/
std::filesystem::path history_dir();

// Converts a civil date (year, month, day) to days since Unix epoch.
// Returns nullopt for invalid dates.
std::optional<int64_t> days_from_civil(int year, unsigned month, unsigned day);

// Converts days since Unix epoch to "YYYY-MM-DD" string.
std::string date_from_days(int64_t days);

// Path for a day file: <history>/writes-YYYY-MM-DD.jsonl
std::filesystem::path day_file_path(const std::filesystem::path& dir, const std::string& date);

// Extracts the date string from a day file name, or nullopt if it doesn't match.
std::optional<std::string> day_from_filename(const std::string& name);

// Removes day files older than keep_days (default 7). Returns removed file names.
bool prune_old(const std::filesystem::path& dir, const std::string& today_date, int64_t keep_days,
               std::vector<std::string>& removed, std::string& err);

// Loads a single day file into a map of process name -> total bytes.
// Missing file returns empty map. Corrupt lines are skipped.
std::map<std::string, uint64_t> load_day(const std::filesystem::path& dir, const std::string& date);

// Writes a day file atomically (tmp + rename). JSONL, sorted by name.
bool save_day(const std::filesystem::path& dir, const std::string& date,
              const std::map<std::string, uint64_t>& day, std::string& err);

// Merges deltas into today's day file. Ignores processes in ignore list
// (case-insensitive). Prunes old files after writing.
bool record_deltas(const std::filesystem::path& dir, const std::string& today_date,
                   const std::vector<std::pair<std::string, uint64_t>>& deltas,
                   const std::vector<std::string>& ignore, std::string& err);

// Aggregates the last days days (including today) into a HistoryWindow.
// days=7 means today + 6 previous days.
HistoryWindow aggregate_window(const std::filesystem::path& dir, const std::string& today_date, int64_t days);

} // namespace swc::history