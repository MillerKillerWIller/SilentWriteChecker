#include "history.hpp"

#include "json.hpp"
#include "temp_path.hpp"
#include "util.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

namespace swc::history {

const int64_t KEEP_DAYS = 7;

namespace {

uint64_t sat_add(uint64_t a, uint64_t b) {
    uint64_t sum = a + b;
    if (sum < a) {
        return UINT64_MAX;
    }
    return sum;
}

// Days-since-epoch without validation (inverse of util::civil_from_days).
std::optional<int64_t> days_from_civil_unchecked(int year, unsigned month, unsigned day) {
    int64_t y = year;
    int64_t m = month;
    int64_t d = day;
    int64_t mp = (m <= 2) ? (m + 9) : (m - 3);
    int64_t doy = (153 * mp + 2) / 5 + d - 1;
    int64_t y_adj = (m <= 2) ? (y - 1) : y;
    int64_t era = (y_adj >= 0 ? y_adj : y_adj - 399) / 400;
    int64_t yoe = y_adj - era * 400; // [0, 399]
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

std::optional<int64_t> parse_date_days(const std::string& date) {
    if (date.size() < 10) {
        return std::nullopt;
    }
    auto parse_part = [](const std::string& s, size_t pos, size_t len, uint64_t max_value) -> std::optional<uint64_t> {
        uint64_t value = 0;
        for (size_t i = 0; i < len; ++i) {
            char c = s[pos + i];
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            value = value * 10 + static_cast<uint64_t>(c - '0');
            if (value > max_value) {
                return std::nullopt;
            }
        }
        return value;
    };
    std::optional<uint64_t> year = parse_part(date, 0, 4, 9999);
    std::optional<uint64_t> month = parse_part(date, 5, 2, 12);
    std::optional<uint64_t> day = parse_part(date, 8, 2, 31);
    if (!year || !month || !day) {
        return std::nullopt;
    }
    return days_from_civil(static_cast<int>(*year), static_cast<unsigned>(*month), static_cast<unsigned>(*day));
}

std::string trim(const std::string& s) {
    size_t i = 0;
    size_t j = s.size();
    auto is_ws = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; };
    while (i < j && is_ws(s[i])) {
        ++i;
    }
    while (j > i && is_ws(s[j - 1])) {
        --j;
    }
    return s.substr(i, j - i);
}

std::string to_lower_ascii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string read_whole_file(const std::filesystem::path& path, bool& ok) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        ok = false;
        return std::string();
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    ok = true;
    return ss.str();
}

} // namespace

std::filesystem::path history_dir() {
    return std::filesystem::path(temp_path::temp_subdir(L"history"));
}

std::optional<int64_t> days_from_civil(int year, unsigned month, unsigned day) {
    std::optional<int64_t> days_opt = days_from_civil_unchecked(year, month, day);
    if (!days_opt) {
        return std::nullopt;
    }
    util::CivilDate c = util::civil_from_days(*days_opt);
    if (c.year == year && c.month == month && c.day == day) {
        return days_opt;
    }
    return std::nullopt;
}

std::string date_from_days(int64_t days) {
    util::CivilDate c = util::civil_from_days(days);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04lld-%02u-%02u", static_cast<long long>(c.year), c.month, c.day);
    return buf;
}

std::filesystem::path day_file_path(const std::filesystem::path& dir, const std::string& date) {
    return dir / ("writes-" + date + ".jsonl");
}

std::optional<std::string> day_from_filename(const std::string& name) {
    const std::string prefix = "writes-";
    const std::string suffix = ".jsonl";
    if (name.size() != prefix.size() + 10 + suffix.size()) {
        return std::nullopt;
    }
    if (name.compare(0, prefix.size(), prefix) != 0 || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return std::nullopt;
    }
    std::string date = name.substr(prefix.size(), 10);
    // Basic format check: YYYY-MM-DD
    if (date[4] == '-' && date[7] == '-') {
        return date;
    }
    return std::nullopt;
}

bool prune_old(const std::filesystem::path& dir, const std::string& today_date, int64_t keep_days,
               std::vector<std::string>& removed, std::string& err) {
    removed.clear();
    std::optional<int64_t> today_days = parse_date_days(today_date);
    if (!today_days) {
        err = "invalid today date";
        return false;
    }
    int64_t cutoff = *today_days - (keep_days - 1);
    std::error_code ec;
    std::filesystem::directory_iterator it(dir, ec);
    if (ec) {
        err = "cannot read history dir: " + ec.message();
        return false;
    }
    for (const auto& entry : it) {
        std::string name = entry.path().filename().string();
        std::optional<std::string> date = day_from_filename(name);
        if (!date) {
            continue;
        }
        std::optional<int64_t> file_days = parse_date_days(*date);
        if (!file_days) {
            continue;
        }
        if (*file_days < cutoff) {
            std::error_code rem_ec;
            if (std::filesystem::remove(entry.path(), rem_ec)) {
                removed.push_back(name);
            }
        }
    }
    return true;
}

std::map<std::string, uint64_t> load_day(const std::filesystem::path& dir, const std::string& date) {
    std::map<std::string, uint64_t> map;
    bool ok = false;
    std::string text = read_whole_file(day_file_path(dir, date), ok);
    if (!ok) {
        return map;
    }
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        line = trim(line);
        if (line.empty()) {
            continue;
        }
        Json v;
        std::string parse_err;
        if (!Json::parse(line, v, parse_err)) {
            continue;
        }
        const Json* name_json = v.get("name");
        const Json* bytes_json = v.get("bytes");
        if (name_json == nullptr || bytes_json == nullptr) {
            continue;
        }
        const std::string* name = name_json->as_string();
        int64_t bytes = 0;
        if (name == nullptr || name->empty() || !bytes_json->as_i64(bytes) || bytes <= 0) {
            continue;
        }
        uint64_t current = 0;
        auto it = map.find(*name);
        if (it != map.end()) {
            current = it->second;
        }
        map[*name] = sat_add(current, static_cast<uint64_t>(bytes));
    }
    return map;
}

bool save_day(const std::filesystem::path& dir, const std::string& date,
              const std::map<std::string, uint64_t>& day, std::string& err) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        err = "cannot create history dir: " + ec.message();
        return false;
    }
    std::filesystem::path path = day_file_path(dir, date);
    std::filesystem::path tmp = path;
    tmp.replace_extension(".jsonl.tmp");
    std::string out;
    for (const auto& entry : day) {
        Json obj = Json::object();
        obj.set("name", Json::string(entry.first));
        obj.set("bytes", Json::integer(static_cast<int64_t>(entry.second)));
        out += obj.compact();
        out.push_back('\n');
    }
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            err = "cannot write history temp file";
            return false;
        }
        f.write(out.data(), static_cast<std::streamsize>(out.size()));
        f.flush();
        if (!f) {
            err = "cannot write history temp file";
            return false;
        }
    }
    // Replace any existing target (Rust fs::rename overwrites on Windows).
    std::error_code rem_ec;
    std::filesystem::remove(path, rem_ec);
    std::error_code ren_ec;
    std::filesystem::rename(tmp, path, ren_ec);
    if (ren_ec) {
        err = "cannot rename history file: " + ren_ec.message();
        return false;
    }
    return true;
}

bool record_deltas(const std::filesystem::path& dir, const std::string& today_date,
                   const std::vector<std::pair<std::string, uint64_t>>& deltas,
                   const std::vector<std::string>& ignore, std::string& err) {
    std::map<std::string, uint64_t> day = load_day(dir, today_date);
    std::set<std::string> ignore_set;
    for (const std::string& s : ignore) {
        ignore_set.insert(to_lower_ascii(s));
    }
    for (const auto& delta : deltas) {
        const std::string& name = delta.first;
        uint64_t bytes = delta.second;
        if (bytes == 0) {
            continue;
        }
        if (ignore_set.count(to_lower_ascii(name)) > 0) {
            continue;
        }
        uint64_t current = 0;
        auto it = day.find(name);
        if (it != day.end()) {
            current = it->second;
        }
        day[name] = sat_add(current, bytes);
    }
    if (!save_day(dir, today_date, day, err)) {
        return false;
    }
    std::vector<std::string> removed;
    if (!prune_old(dir, today_date, KEEP_DAYS, removed, err)) {
        return false;
    }
    return true;
}

HistoryWindow aggregate_window(const std::filesystem::path& dir, const std::string& today_date, int64_t days) {
    HistoryWindow win;
    std::optional<int64_t> today_days_opt = parse_date_days(today_date);
    int64_t today_days = today_days_opt ? *today_days_opt : 0;
    for (int64_t i = 0; i < days; ++i) {
        int64_t d = today_days - i;
        if (d > today_days) {
            continue;
        }
        std::string date = date_from_days(d);
        std::map<std::string, uint64_t> day_map = load_day(dir, date);
        if (!day_map.empty()) {
            win.days_with_data += 1;
            if (i > 0) {
                win.has_previous_day = true;
            }
            for (const auto& entry : day_map) {
                uint64_t current = 0;
                auto it = win.totals.find(entry.first);
                if (it != win.totals.end()) {
                    current = it->second;
                }
                win.totals[entry.first] = sat_add(current, entry.second);
            }
        }
    }
    return win;
}

} // namespace swc::history