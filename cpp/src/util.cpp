#include "util.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>

namespace swc::util {

double now_unix() {
    using namespace std::chrono;
    auto now = system_clock::now().time_since_epoch();
    return duration_cast<duration<double>>(now).count();
}

uint64_t now_unix_secs() {
    double t = now_unix();
    return t > 0.0 ? static_cast<uint64_t>(t) : 0;
}

namespace {

struct CivilTime {
    int64_t year;
    unsigned month;
    unsigned day;
    uint64_t hour;
    uint64_t minute;
    uint64_t second;
};

// Howard Hinnant's civil_from_days algorithm (days since 1970-01-01).
CivilTime split_unix(uint64_t unix_secs) {
    int64_t days = static_cast<int64_t>(unix_secs / 86400ULL);
    uint64_t rem = unix_secs % 86400ULL;
    CivilDate c = civil_from_days(days);
    CivilTime t;
    t.year = c.year;
    t.month = c.month;
    t.day = c.day;
    t.hour = rem / 3600;
    t.minute = (rem % 3600) / 60;
    t.second = rem % 60;
    return t;
}

} // namespace

CivilDate civil_from_days(int64_t days) {
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    unsigned d = static_cast<unsigned>(doy - (153 * mp + 2) / 5 + 1);
    unsigned m = static_cast<unsigned>(mp < 10 ? mp + 3 : mp - 9);
    CivilDate c;
    c.year = (m <= 2) ? y + 1 : y;
    c.month = m;
    c.day = d;
    return c;
}

std::string date_utc(uint64_t unix_secs) {
    int64_t days = static_cast<int64_t>(unix_secs / 86400ULL);
    CivilDate c = civil_from_days(days);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04lld-%02u-%02u", static_cast<long long>(c.year), c.month, c.day);
    return buf;
}

std::string format_utc(uint64_t unix_secs) {
    CivilTime t = split_unix(unix_secs);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04lld-%02u-%02uT%02llu:%02llu:%02lluZ", static_cast<long long>(t.year),
                  t.month, t.day, static_cast<unsigned long long>(t.hour),
                  static_cast<unsigned long long>(t.minute), static_cast<unsigned long long>(t.second));
    return buf;
}

std::string compact_utc(uint64_t unix_secs) {
    CivilTime t = split_unix(unix_secs);
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04lld%02u%02u-%02llu%02llu%02llu", static_cast<long long>(t.year), t.month,
                  t.day, static_cast<unsigned long long>(t.hour),
                  static_cast<unsigned long long>(t.minute), static_cast<unsigned long long>(t.second));
    return buf;
}

std::string fmt0(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.0f", v);
    return buf;
}

std::string fmt1(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    return buf;
}

std::string fmt2(double v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return buf;
}

std::string human_bytes(uint64_t bytes) {
    const double KB = 1e3;
    const double MB = 1e6;
    const double GB = 1e9;
    const double TB = 1e12;
    double b = static_cast<double>(bytes);
    char buf[64];
    if (b >= TB) {
        std::snprintf(buf, sizeof(buf), "%.2f TB", b / TB);
        return buf;
    }
    if (b >= GB) {
        std::snprintf(buf, sizeof(buf), "%.2f GB", b / GB);
        return buf;
    }
    if (b >= MB) {
        std::snprintf(buf, sizeof(buf), "%.2f MB", b / MB);
        return buf;
    }
    if (b >= KB) {
        std::snprintf(buf, sizeof(buf), "%.2f KB", b / KB);
        return buf;
    }
    return std::to_string(bytes) + " B";
}

std::string human_rate(double bytes_per_sec) {
    if (!std::isfinite(bytes_per_sec) || bytes_per_sec <= 0.0) {
        return "0 B/s";
    }
    double rounded = std::round(bytes_per_sec);
    uint64_t v = rounded <= 0.0 ? 0 : (rounded >= 1.8446744073709552e19 ? UINT64_MAX
                                                                         : static_cast<uint64_t>(rounded));
    return human_bytes(v) + "/s";
}

std::wstring widen_ascii(const std::string& s) {
    std::wstring out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<wchar_t>(c));
    }
    return out;
}

std::string narrow_ascii(const std::wstring& w) {
    std::string out;
    out.reserve(w.size());
    for (wchar_t c : w) {
        out.push_back(static_cast<char>(c & 0xFF));
    }
    return out;
}

} // namespace swc::util
