#include "gui.hpp"

#include "config.hpp"
#include "temp_path.hpp"
#include "util.hpp"
#include "win.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace swc::gui {

namespace {

constexpr uint64_t FILETIME_UNIX_EPOCH = 116444736000000000ULL;
constexpr uint64_t WRITE_SATURATION = std::numeric_limits<uint64_t>::max();

size_t utf8_char_count(const std::string& s) {
    size_t count = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0) != 0x80) {
            ++count;
        }
    }
    return count;
}

size_t utf8_prefix_bytes(const std::string& s, size_t max_chars) {
    size_t i = 0;
    size_t chars = 0;
    while (i < s.size() && chars < max_chars) {
        ++i;
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) {
            ++i;
        }
        ++chars;
    }
    return i;
}

uint64_t saturating_add(uint64_t a, uint64_t b) {
    return a > WRITE_SATURATION - b ? WRITE_SATURATION : a + b;
}

bool parse_hex_color(const std::string& s, COLORREF& out) {
    if (s.size() != 7 || s[0] != '#') {
        return false;
    }
    unsigned int r = 0, g = 0, b = 0;
    for (int i = 0; i < 2; ++i) {
        char c = s[1 + i];
        int v = (c >= '0' && c <= '9') ? (c - '0') : ((c >= 'A' && c <= 'F') ? (c - 'A' + 10) :
                                                             ((c >= 'a' && c <= 'f') ? (c - 'a' + 10) : -1));
        if (v < 0) return false;
        r = r * 16 + static_cast<unsigned int>(v);
    }
    for (int i = 0; i < 2; ++i) {
        char c = s[3 + i];
        int v = (c >= '0' && c <= '9') ? (c - '0') : ((c >= 'A' && c <= 'F') ? (c - 'A' + 10) :
                                                             ((c >= 'a' && c <= 'f') ? (c - 'a' + 10) : -1));
        if (v < 0) return false;
        g = g * 16 + static_cast<unsigned int>(v);
    }
    for (int i = 0; i < 2; ++i) {
        char c = s[5 + i];
        int v = (c >= '0' && c <= '9') ? (c - '0') : ((c >= 'A' && c <= 'F') ? (c - 'A' + 10) :
                                                             ((c >= 'a' && c <= 'f') ? (c - 'a' + 10) : -1));
        if (v < 0) return false;
        b = b * 16 + static_cast<unsigned int>(v);
    }
    out = RGB(static_cast<BYTE>(r), static_cast<BYTE>(g), static_cast<BYTE>(b));
    return true;
}

} // namespace

SortBy sort_by_from_str(const std::string& s) {
    if (s == "life_per_year") {
        return SortBy::LifePerYear;
    }
    if (s == "rate_mb_s") {
        return SortBy::RateMbS;
    }
    return SortBy::WrittenBytes;
}

uint64_t now_filetime() {
    auto now = std::chrono::system_clock::now().time_since_epoch();
    auto ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    if (ticks < 0) {
        return FILETIME_UNIX_EPOCH;
    }
    return static_cast<uint64_t>(ticks / 100) + FILETIME_UNIX_EPOCH;
}

std::vector<Aggregated> aggregate_processes(
    const std::vector<std::tuple<std::string, uint64_t, double, double, std::optional<std::string>>>& entries,
    SortBy sort_by) {
    struct Acc {
        uint64_t write_bytes = 0;
        double day_bytes = 0.0;
        double rate_bps = 0.0;
        uint32_t processes = 0;
        std::optional<std::string> exe_path;
    };
    std::map<std::string, Acc> by_name;
    for (const auto& entry : entries) {
        const std::string& name = std::get<0>(entry);
        uint64_t write_bytes = std::get<1>(entry);
        double day_bytes = std::get<2>(entry);
        double rate_bps = std::get<3>(entry);
        const std::optional<std::string>& exe_path = std::get<4>(entry);
        Acc& acc = by_name[name];
        acc.write_bytes = saturating_add(acc.write_bytes, write_bytes);
        acc.day_bytes += day_bytes;
        acc.rate_bps += rate_bps;
        ++acc.processes;
        if (exe_path.has_value() && !acc.exe_path.has_value()) {
            acc.exe_path = *exe_path;
        }
    }
    std::vector<Aggregated> out;
    out.reserve(by_name.size());
    for (auto& kv : by_name) {
        Aggregated agg;
        agg.name = kv.first;
        agg.write_bytes = kv.second.write_bytes;
        agg.day_bytes = kv.second.day_bytes;
        agg.rate_bps = kv.second.rate_bps;
        agg.processes = kv.second.processes;
        agg.exe_path = kv.second.exe_path;
        out.push_back(std::move(agg));
    }
    switch (sort_by) {
        case SortBy::LifePerYear:
            std::sort(out.begin(), out.end(), [](const Aggregated& a, const Aggregated& b) {
                double pa = ssd_percent_per_year(a.day_bytes, 0).value_or(0.0);
                double pb = ssd_percent_per_year(b.day_bytes, 0).value_or(0.0);
                if (pa != pb) return pa > pb;
                return a.name < b.name;
            });
            break;
        case SortBy::RateMbS:
            std::sort(out.begin(), out.end(), [](const Aggregated& a, const Aggregated& b) {
                if (a.rate_bps != b.rate_bps) return a.rate_bps > b.rate_bps;
                return a.name < b.name;
            });
            break;
        case SortBy::WrittenBytes:
        default:
            std::sort(out.begin(), out.end(), [](const Aggregated& a, const Aggregated& b) {
                if (a.write_bytes != b.write_bytes) return a.write_bytes > b.write_bytes;
                return a.name < b.name;
            });
            break;
    }
    return out;
}

std::vector<Aggregated> aggregate_snapshot(const std::vector<collector::ProcessWrite>& samples, uint64_t now_ft,
                                           const rolling::RollingWindow& rolling, double now_secs) {
    std::map<std::string, double> rate_map;
    for (const auto& stat : rolling.stats(now_secs)) {
        rate_map[stat.name] = stat.rate_60;
    }
    std::vector<std::tuple<std::string, uint64_t, double, double, std::optional<std::string>>> entries;
    entries.reserve(samples.size());
    for (const auto& sample : samples) {
        double age_secs = 86400.0;
        if (sample.creation_filetime.has_value() && now_ft > *sample.creation_filetime) {
            age_secs = static_cast<double>(now_ft - *sample.creation_filetime) / 1e7;
            if (age_secs < 1.0) {
                age_secs = 1.0;
            }
        }
        double day_bytes = static_cast<double>(sample.write_bytes) * 86400.0 / age_secs;
        double rate_bps = 0.0;
        auto it = rate_map.find(sample.name);
        if (it != rate_map.end()) {
            rate_bps = it->second;
        }
        entries.emplace_back(sample.name, sample.write_bytes, day_bytes, rate_bps, sample.exe_path);
    }
    return aggregate_processes(entries, SortBy::WrittenBytes);
}

std::optional<double> ssd_percent_per_year(double day_bytes, uint64_t rated_tbw_bytes) {
    if (rated_tbw_bytes == 0 || !std::isfinite(day_bytes) || day_bytes < 0.0) {
        return std::nullopt;
    }
    return day_bytes * 365.0 * 100.0 / static_cast<double>(rated_tbw_bytes);
}

std::string format_ssd_life(const std::optional<double>& percent_per_year) {
    if (!percent_per_year.has_value() || !std::isfinite(*percent_per_year) || *percent_per_year < 0.0) {
        return "n/a";
    }
    double p = *percent_per_year;
    char buf[32];
    if (p < 0.1) {
        return "under 0.1%";
    }
    if (p < 1.0) {
        std::snprintf(buf, sizeof(buf), "%.1f%%", std::floor(p * 10.0) / 10.0);
        return buf;
    }
    if (p < 10.0) {
        std::snprintf(buf, sizeof(buf), "%.1f%%", p);
        return buf;
    }
    std::snprintf(buf, sizeof(buf), "%.0f%%", p);
    return buf;
}

std::string format_written(uint64_t bytes, const std::string& unit_mode) {
    bool binary = (unit_mode == "binary");
    static const char* const kDecUnits[5] = {"B", "KB", "MB", "GB", "TB"};
    static const char* const kBinUnits[5] = {"B", "KiB", "MiB", "GiB", "TiB"};
    const char* const* units = binary ? kBinUnits : kDecUnits;
    double base = binary ? 1024.0 : 1000.0;
    if (bytes < static_cast<uint64_t>(base)) {
        return std::to_string(bytes) + " B";
    }
    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= base && unit + 1 < 5) {
        value /= base;
        ++unit;
    }
    if (unit + 1 < 5 && std::round(value * 10.0) >= 10000.0) {
        value /= base;
        ++unit;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f %s", value, units[unit]);
    return buf;
}

std::string format_rate(double bps, const std::string& unit_mode) {
    bool binary = (unit_mode == "binary");
    static const char* const kDecUnits[5] = {"B/s", "KB/s", "MB/s", "GB/s", "TB/s"};
    static const char* const kBinUnits[5] = {"B/s", "KiB/s", "MiB/s", "GiB/s", "TiB/s"};
    const char* const* units = binary ? kBinUnits : kDecUnits;
    double base = binary ? 1024.0 : 1000.0;
    if (bps < base) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.0f %s", bps, units[0]);
        return buf;
    }
    double value = bps;
    size_t unit = 0;
    while (value >= base && unit + 1 < 5) {
        value /= base;
        ++unit;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f %s", value, units[unit]);
    return buf;
}

std::string truncate_name(const std::string& name, size_t max_chars) {
    if (utf8_char_count(name) <= max_chars) {
        return name;
    }
    if (max_chars == 0) {
        return {};
    }
    if (max_chars <= 3) {
        return name.substr(0, utf8_prefix_bytes(name, max_chars));
    }
    return name.substr(0, utf8_prefix_bytes(name, max_chars - 3)) + "...";
}

std::vector<TopRow> rows_from_snapshot(const std::vector<collector::ProcessWrite>& samples, uint64_t rated_tbw_bytes,
                                       uint64_t now_ft, const rolling::RollingWindow& rolling, double now_secs,
                                       size_t limit, double hide_under_mb, SortBy sort_by) {
    std::vector<Aggregated> aggregated = aggregate_snapshot(samples, now_ft, rolling, now_secs);
    double hide_threshold = hide_under_mb * 1e6;
    std::vector<Aggregated> filtered;
    filtered.reserve(aggregated.size());
    for (const auto& agg : aggregated) {
        if (static_cast<double>(agg.write_bytes) < hide_threshold) {
            continue;
        }
        filtered.push_back(agg);
    }
    // Re-sort filtered by sort_by (aggregate_processes already sorted, but
    // filtering can change relative order for rate/life sorts).
    struct Acc {
        uint64_t write_bytes;
        double day_bytes;
        double rate_bps;
        std::string name;
    };
    std::vector<Acc> accs;
    accs.reserve(filtered.size());
    for (const auto& f : filtered) {
        accs.push_back({f.write_bytes, f.day_bytes, f.rate_bps, f.name});
    }
    switch (sort_by) {
        case SortBy::LifePerYear:
            std::sort(accs.begin(), accs.end(), [](const Acc& a, const Acc& b) {
                double pa = ssd_percent_per_year(a.day_bytes, 0).value_or(0.0);
                double pb = ssd_percent_per_year(b.day_bytes, 0).value_or(0.0);
                if (pa != pb) return pa > pb;
                return a.name < b.name;
            });
            break;
        case SortBy::RateMbS:
            std::sort(accs.begin(), accs.end(), [](const Acc& a, const Acc& b) {
                if (a.rate_bps != b.rate_bps) return a.rate_bps > b.rate_bps;
                return a.name < b.name;
            });
            break;
        case SortBy::WrittenBytes:
        default:
            std::sort(accs.begin(), accs.end(), [](const Acc& a, const Acc& b) {
                if (a.write_bytes != b.write_bytes) return a.write_bytes > b.write_bytes;
                return a.name < b.name;
            });
            break;
    }
    if (limit > 0 && filtered.size() > limit) {
        filtered.resize(limit);
    }
    // Rebuild filtered in sorted order.
    std::vector<Aggregated> sorted;
    sorted.reserve(accs.size());
    for (const auto& a : accs) {
        for (const auto& f : filtered) {
            if (f.name == a.name) {
                sorted.push_back(f);
                break;
            }
        }
    }
    std::vector<TopRow> rows;
    rows.reserve(sorted.size());
    for (const auto& agg : sorted) {
        TopRow row;
        row.name = agg.name;
        row.write_bytes = agg.write_bytes;
        row.day_bytes = agg.day_bytes;
        row.rate_bps = agg.rate_bps;
        row.processes = agg.processes;
        row.life = format_ssd_life(ssd_percent_per_year(agg.day_bytes, rated_tbw_bytes));
        row.exe_path = agg.exe_path;
        rows.push_back(std::move(row));
    }
    return rows;
}

// ---------------------------------------------------------------------------
// Win32 window
// ---------------------------------------------------------------------------

namespace {

constexpr UINT_PTR kTimerId = 1;
constexpr int kIdiAppIcon = 101;

constexpr UINT kDpiChangedMsg = 0x02E0;
constexpr UINT kMouseLeaveMsg = 0x02A3;
constexpr int kDpiAwarenessPerMonitorV2 = -4;

constexpr int kCmdOpenExplorer = 1001;
constexpr int kCmdIgnoreProcess = 1002;
constexpr int kCmdCopyRow = 1003;
constexpr int kCmdAdminRelaunch = 1004;

const wchar_t* const kFooterTextLight =
    L"SSD life/year is an estimate: how much of a typical 1 TB drive's rated life this pace would use in a year. "
    L"Smaller drives wear faster. Writing a lot is not a fault by itself, and what programs write to files is not "
    L"exactly what the SSD writes.";

struct Colors {
    COLORREF bg;
    COLORREF title;
    COLORREF text;
    COLORREF muted;
    COLORREF footer;
    COLORREF separator;
    COLORREF track;
    COLORREF primary;
    COLORREF primary_hover;
    COLORREF primary_pressed;
    COLORREF btn_border;
    COLORREF btn_hover;
    COLORREF btn_pressed;
    COLORREF bar;
    COLORREF warn_bar;
    COLORREF warn_text;
};

Colors light_colors() {
    Colors c{};
    c.bg = RGB(0xF7, 0xF9, 0xFC);
    c.title = RGB(0x1D, 0x4E, 0xD8);
    c.text = RGB(0x1F, 0x29, 0x37);
    c.muted = RGB(0x5B, 0x6B, 0x82);
    c.footer = RGB(0x66, 0x70, 0x85);
    c.separator = RGB(0xE2, 0xE8, 0xF0);
    c.track = RGB(0xE7, 0xEE, 0xF3);
    c.primary = RGB(0x1D, 0x4E, 0xD8);
    c.primary_hover = RGB(0x1E, 0x40, 0xAF);
    c.primary_pressed = RGB(0x1E, 0x3A, 0x8A);
    c.btn_border = RGB(0xCB, 0xD5, 0xE1);
    c.btn_hover = RGB(0xF1, 0xF5, 0xF9);
    c.btn_pressed = RGB(0xE2, 0xE8, 0xF0);
    c.bar = RGB(0x16, 0xA3, 0x7A);
    c.warn_bar = RGB(0xF5, 0x9E, 0x0B);
    c.warn_text = RGB(0x92, 0x40, 0x00);
    return c;
}

Colors dark_colors() {
    Colors c{};
    c.bg = RGB(0x0F, 0x17, 0x2A);
    c.title = RGB(0x38, 0xBD, 0xF8);
    c.text = RGB(0xF8, 0xFA, 0xFC);
    c.muted = RGB(0x94, 0xA3, 0xB8);
    c.footer = RGB(0x94, 0xA3, 0xB8);
    c.separator = RGB(0x1E, 0x29, 0x3B);
    c.track = RGB(0x33, 0x41, 0x55);
    c.primary = RGB(0x38, 0xBD, 0xF8);
    c.primary_hover = RGB(0x3B, 0x82, 0xF6);
    c.primary_pressed = RGB(0x25, 0x63, 0xEB);
    c.btn_border = RGB(0x33, 0x41, 0x55);
    c.btn_hover = RGB(0x1E, 0x29, 0x3B);
    c.btn_pressed = RGB(0x0F, 0x17, 0x2A);
    c.bar = RGB(0x16, 0xA3, 0x7A);
    c.warn_bar = RGB(0xF5, 0x9E, 0x0B);
    c.warn_text = RGB(0xFD, 0xBA, 0x74);
    return c;
}

struct Fonts {
    HFONT title = nullptr;
    HFONT subtitle = nullptr;
    HFONT column = nullptr;
    HFONT row = nullptr;
    HFONT footer = nullptr;
    HFONT button = nullptr;
};

HFONT make_font(double px_size, int weight, double s) {
    int height = -static_cast<int>(std::lround(px_size * s));
    if (height == 0) {
        height = -1;
    }
    return CreateFontW(height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}

Fonts create_fonts(UINT dpi) {
    const double s = static_cast<double>(dpi) / 96.0;
    Fonts f;
    f.title = make_font(23.0, FW_BOLD, s);
    f.subtitle = make_font(13.0, FW_NORMAL, s);
    f.column = make_font(11.0, FW_SEMIBOLD, s);
    f.row = make_font(14.0, FW_NORMAL, s);
    f.footer = make_font(12.0, FW_NORMAL, s);
    f.button = make_font(13.0, FW_SEMIBOLD, s);
    return f;
}

void destroy_fonts(Fonts& f) {
    HFONT* all[6] = {&f.title, &f.subtitle, &f.column, &f.row, &f.footer, &f.button};
    for (HFONT* slot : all) {
        if (*slot != nullptr) {
            DeleteObject(*slot);
        }
        *slot = nullptr;
    }
}

struct RowHit {
    RECT rect;
    size_t index;
};

struct GuiState {
    HWND hwnd = nullptr;
    UINT dpi = 96;
    Fonts fonts;
    Colors colors;
    std::vector<TopRow> rows;
    uint64_t max_bytes = 0;
    uint64_t rated_tbw_bytes = 600000000000000ULL;
    bool hover_refresh = false;
    bool hover_close = false;
    bool hover_admin = false;
    bool pressed_refresh = false;
    bool pressed_close = false;
    bool pressed_admin = false;
    bool tracking = false;
    RECT refresh_rect{};
    RECT close_rect{};
    RECT admin_rect{};
    int right_click_row = -1;
    int sort_column = 0; // 0=name,1=written,2=life,3=rate
    SortBy sort_by = SortBy::WrittenBytes;
    bool sort_ascending = false;
    rolling::RollingWindow rolling;
    history::HistoryWindow history_window;
    std::vector<VolumeInfo> warn_volumes;
    std::wstring exe_path;
    uint32_t refresh_interval_secs = 5;
    std::vector<RowHit> row_hits;

    void load_config() {
        Config cfg;
        bool created = false;
        std::string err;
        if (config_load_or_create(temp_path::config_path(), cfg, created, err)) {
            rated_tbw_bytes = cfg.rated_tbw_bytes;
            refresh_interval_secs = cfg.ui.refresh_interval_secs;
            colors = (cfg.ui.theme == "dark") ? dark_colors() : light_colors();
            if (parse_hex_color(cfg.ui.bar_color, colors.bar)) {
                // bar color overridden
            }
            sort_by = sort_by_from_str(cfg.ui.sort_by);
        } else {
            rated_tbw_bytes = (Config{}).rated_tbw_bytes;
            colors = light_colors();
        }
        if (rated_tbw_bytes == 0) {
            rated_tbw_bytes = 1;
        }
    }

    void refresh_data() {
        load_config();
        auto snapshot = collector::process_write_snapshot();
        double now_secs = util::now_unix();
        rows = rows_from_snapshot(snapshot.first, rated_tbw_bytes, now_filetime(), rolling, now_secs,
                                  static_cast<size_t>(0), 0.0, sort_by);
        max_bytes = rows.empty() ? 0 : rows.front().write_bytes;
        // Warn volumes: drives >= volume_warn_percent.
        warn_volumes.clear();
        // Re-load config for volume_warn_percent / hide_under_mb / max_rows.
        Config cfg2;
        bool created2 = false;
        std::string err2;
        if (config_load_or_create(temp_path::config_path(), cfg2, created2, err2)) {
            double threshold = cfg2.ui.volume_warn_percent;
            // Enumerate logical drives.
            wchar_t buf[4096];
            DWORD n = GetLogicalDriveStringsW(4096, buf);
            if (n > 0 && n <= 4096) {
                const wchar_t* p = buf;
                while (*p) {
                    std::wstring root(p);
                    ULARGE_INTEGER free_bytes, total_bytes;
                    if (GetDiskFreeSpaceExW(root.c_str(), &free_bytes, &total_bytes, nullptr)) {
                        double used = 0.0;
                        if (total_bytes.QuadPart > 0) {
                            used = static_cast<double>(total_bytes.QuadPart - free_bytes.QuadPart) /
                                   static_cast<double>(total_bytes.QuadPart) * 100.0;
                        }
                        if (used >= threshold) {
                            VolumeInfo v;
                            v.mount = util::narrow_ascii(root);
                            v.used_percent = used;
                            v.size_bytes = total_bytes.QuadPart;
                            v.free_bytes = free_bytes.QuadPart;
                            warn_volumes.push_back(v);
                        }
                    }
                    p += root.size() + 1;
                }
            }
        }
    }
};

GuiState* g_state = nullptr;

void update_dpi(GuiState& st, UINT dpi) {
    if (dpi == 0 || dpi == st.dpi) {
        return;
    }
    st.dpi = dpi;
    destroy_fonts(st.fonts);
    st.fonts = create_fonts(dpi);
}

int scaled(double v, double s) {
    return static_cast<int>(std::lround(v * s));
}

void fill_rect(HDC hdc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(hdc, &rect, brush);
    DeleteObject(brush);
}

void fill_round_rect(HDC hdc, const RECT& rect, int radius, COLORREF fill, std::optional<COLORREF> border) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border.has_value() ? *border : fill);
    HGDIOBJ old_brush = SelectObject(hdc, brush);
    HGDIOBJ old_pen = SelectObject(hdc, pen);
    const int d = radius * 2;
    RoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, d, d);
    SelectObject(hdc, old_brush);
    SelectObject(hdc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);
}

int draw_text(HDC hdc, const std::wstring& text, RECT rc, HFONT font, COLORREF color, UINT flags) {
    if (font == nullptr || text.empty() || rc.right <= rc.left) {
        return 0;
    }
    HGDIOBJ old = SelectObject(hdc, font);
    SetTextColor(hdc, color);
    SetBkMode(hdc, TRANSPARENT);
    int result = DrawTextW(hdc, text.c_str(), -1, &rc, flags);
    SelectObject(hdc, old);
    return result;
}

int measure_text_height(HDC hdc, const std::wstring& text, int width, HFONT font) {
    HGDIOBJ old = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    RECT rc{0, 0, width > 0 ? width : 1, 0};
    DrawTextW(hdc, text.c_str(), -1, &rc, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(hdc, old);
    int height = rc.bottom - rc.top;
    return height > 0 ? height : 1;
}

std::wstring s2ws(const std::string& s) {
    return util::widen_ascii(s);
}

void draw_button(HDC hdc, const RECT& rect, const wchar_t* label, bool primary, bool hovered, bool pressed,
                 HFONT font, double s, const Colors& c) {
    COLORREF fill = c.btn_border;
    COLORREF border = c.btn_border;
    COLORREF text_color = c.text;
    if (primary) {
        fill = pressed ? c.primary_pressed : (hovered ? c.primary_hover : c.primary);
        border = fill;
        text_color = RGB(0xFF, 0xFF, 0xFF);
    } else {
        fill = pressed ? c.btn_pressed : (hovered ? c.btn_hover : c.bg);
    }
    fill_round_rect(hdc, rect, scaled(8.0, s), fill, border);
    draw_text(hdc, label, rect, font, text_color,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

std::wstring title_text(const Config& cfg) {
    if (cfg.ui.language == "en") {
        return L"Most written in the last 7 days";
    }
    return L"Meist geschrieben in den letzten 7 Tagen";
}

std::wstring subtitle_text(bool history_ready, const Config& cfg) {
    if (cfg.ui.language == "en") {
        if (history_ready) {
            return L"Based on 7-day history";
        }
        return L"Current snapshot / process I/O since start - no 7-day history recorded yet";
    }
    if (history_ready) {
        return L"Basierend auf 7-Tage-Historie";
    }
    return L"Aktueller Snapshot / Prozess-I/O seit Start - noch keine 7-Tage-Historie";
}

std::wstring column_label(int col, SortBy sort_by, const Config& cfg) {
    (void)sort_by;
    bool en = (cfg.ui.language == "en");
    switch (col) {
        case 0: return en ? L"Process" : L"Prozess";
        case 1: return en ? L"Written" : L"Geschrieben";
        case 2: return en ? L"SSD life/yr" : L"SSD-Leben/Jahr";
        case 3: return en ? L"Write rate" : L"Schreibrate";
        default: return L"";
    }
}

void paint(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w > 0 && h > 0 && g_state != nullptr) {
        GuiState& st = *g_state;
        const double s = static_cast<double>(st.dpi) / 96.0;
        const int m = scaled(28.0, s);
        const int right = w - m;
        const int inner_w = std::max(1, right - m);

        // Background
        fill_rect(hdc, rc, st.colors.bg);

        // Config for labels
        Config cfg;
        bool created = false;
        std::string err;
        config_load_or_create(temp_path::config_path(), cfg, created, err);

        // Header
        const int title_y = m - scaled(4.0, s);
        const int title_h = scaled(36.0, s);
        RECT title_rect{m, title_y, right, title_y + title_h};
        draw_text(hdc, title_text(cfg), title_rect, st.fonts.title, st.colors.title,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        const int sub_y = title_y + title_h;
        const int sub_h = scaled(20.0, s);
        RECT sub_rect{m, sub_y, right, sub_y + sub_h};
        draw_text(hdc, subtitle_text(st.history_window.is_ready(), cfg), sub_rect, st.fonts.subtitle, st.colors.muted,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        // Volume warn strip
        int warn_y = sub_y + sub_h + scaled(10.0, s);
        if (!st.warn_volumes.empty()) {
            const int strip_h = scaled(24.0, s);
            RECT strip{m, warn_y, right, warn_y + strip_h};
            fill_round_rect(hdc, strip, scaled(6.0, s), st.colors.warn_bar, std::nullopt);
            std::wstring warn_label =
                cfg.ui.language == "en" ? L"Volumes nearly full: " : L"Laufwerke fast voll: ";
            for (size_t i = 0; i < st.warn_volumes.size(); ++i) {
                if (i > 0) {
                    warn_label += L"  ";
                }
                wchar_t num[32];
                std::swprintf(num, sizeof(num) / sizeof(num[0]), L"%.1f%%", st.warn_volumes[i].used_percent);
                warn_label += s2ws(st.warn_volumes[i].mount) + L" " + num;
            }
            RECT warn_text{m + scaled(10.0, s), warn_y, right - scaled(10.0, s), warn_y + strip_h};
            draw_text(hdc, warn_label, warn_text, st.fonts.row, st.colors.warn_text,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            warn_y += strip_h + scaled(8.0, s);
        }

        // Column geometry
        const int name_w = static_cast<int>(inner_w * 0.26);
        const int bar_x = m + static_cast<int>(inner_w * 0.30);
        const int bar_w = static_cast<int>(inner_w * 0.30);
        const int written_right = m + static_cast<int>(inner_w * 0.80);

        // Column headers
        const int col_y = warn_y + scaled(8.0, s);
        const int col_h = scaled(18.0, s);
        const UINT col_flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
        RECT col_process{m, col_y, m + name_w, col_y + col_h};
        draw_text(hdc, column_label(0, st.sort_by, cfg), col_process, st.fonts.column, st.colors.muted,
                  DT_LEFT | col_flags);
        if (bar_w > scaled(40.0, s)) {
            RECT col_bar{bar_x, col_y, bar_x + bar_w, col_y + col_h};
            draw_text(hdc, L"", col_bar, st.fonts.column, st.colors.muted, DT_LEFT | col_flags);
        }
        RECT col_written{std::max(0, written_right - scaled(200.0, s)), col_y, written_right, col_y + col_h};
        draw_text(hdc, column_label(1, st.sort_by, cfg), col_written, st.fonts.column, st.colors.muted,
                  DT_RIGHT | col_flags);
        RECT col_life{std::max(0, right - scaled(160.0, s)), col_y, right - scaled(40.0, s), col_y + col_h};
        draw_text(hdc, column_label(2, st.sort_by, cfg), col_life, st.fonts.column, st.colors.muted,
                  DT_RIGHT | col_flags);
        RECT col_rate{std::max(0, right - scaled(150.0, s)), col_y, right, col_y + col_h};
        draw_text(hdc, column_label(3, st.sort_by, cfg), col_rate, st.fonts.column, st.colors.muted,
                  DT_RIGHT | col_flags);

        const int sep_y = col_y + col_h + scaled(6.0, s);
        RECT sep{m, sep_y, right, sep_y + 1};
        fill_rect(hdc, sep, st.colors.separator);

        // Buttons (bottom right)
        const int btn_h = scaled(34.0, s);
        const int btn_w = scaled(110.0, s);
        const int btn_gap = scaled(10.0, s);
        const int btn_y = h - m - btn_h;
        st.admin_rect = RECT{right - btn_w, btn_y, right, btn_y + btn_h};
        st.close_rect = RECT{st.admin_rect.left - btn_gap - btn_w, btn_y, st.admin_rect.left - btn_gap,
                             btn_y + btn_h};
        st.refresh_rect = RECT{st.close_rect.left - btn_gap - btn_w, btn_y, st.close_rect.left - btn_gap,
                               btn_y + btn_h};

        // Footer explanation above the buttons
        const int footer_h = measure_text_height(hdc, kFooterTextLight, inner_w, st.fonts.footer);
        const int footer_bottom = btn_y - scaled(12.0, s);
        const int footer_top = footer_bottom - footer_h;
        RECT footer_rect{m, footer_top, right, footer_bottom};
        draw_text(hdc, kFooterTextLight, footer_rect, st.fonts.footer, st.colors.footer,
                  DT_LEFT | DT_WORDBREAK | DT_TOP | DT_NOPREFIX);

        // Rows
        st.row_hits.clear();
        const int rows_top = sep_y + scaled(8.0, s);
        const int rows_bottom = footer_top - scaled(12.0, s);
        const int row_h = scaled(30.0, s);
        const size_t visible =
            (row_h > 0 && rows_bottom > rows_top) ? static_cast<size_t>((rows_bottom - rows_top) / row_h) : 0;

        if (st.rows.empty()) {
            RECT empty{m, rows_top, right, rows_top + row_h * 2};
            draw_text(hdc, cfg.ui.language == "en" ? L"No process write data available."
                                                   : L"Keine Prozess-Schreibdaten verf\u00fcgbar.",
                      empty, st.fonts.row, st.colors.muted, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        } else if (visible > 0) {
            const double row_px = 14.0 * s;
            const size_t max_chars = static_cast<size_t>(std::max(4.0, std::floor(static_cast<double>(name_w) /
                                                                                (row_px * 0.58))));
            const int bar_h = std::max(4, scaled(10.0, s));
            const UINT row_flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
            const size_t count = std::min(visible, st.rows.size());

            for (size_t i = 0; i < count; ++i) {
                const TopRow& row = st.rows[i];
                const int top = rows_top + static_cast<int>(i) * row_h;
                const int center = top + row_h / 2;

                // Row hit rect (full width) for right-click.
                RECT row_rc{m, top, right, top + row_h};
                st.row_hits.push_back({row_rc, i});

                RECT name_rc{m, top, m + name_w, top + row_h};
                draw_text(hdc, s2ws(truncate_name(row.name, max_chars)), name_rc, st.fonts.row, st.colors.text,
                          DT_LEFT | row_flags);

                RECT track{bar_x, center - bar_h / 2, bar_x + bar_w, center - bar_h / 2 + bar_h};
                fill_round_rect(hdc, track, bar_h / 2, st.colors.track, std::nullopt);
                if (st.max_bytes > 0 && row.write_bytes > 0 && bar_w > 0) {
                    double ratio = static_cast<double>(row.write_bytes) / static_cast<double>(st.max_bytes);
                    int fill_w = static_cast<int>(std::lround(static_cast<double>(bar_w) * ratio));
                    fill_w = std::max(bar_h, std::min(bar_w, fill_w));
                    RECT fill{bar_x, track.top, bar_x + fill_w, track.bottom};
                    fill_round_rect(hdc, fill, bar_h / 2, st.colors.bar, std::nullopt);
                }

                RECT written_rc{std::max(m, written_right - scaled(180.0, s)), top, written_right, top + row_h};
                draw_text(hdc, s2ws(format_written(row.write_bytes, cfg.ui.unit_mode)), written_rc, st.fonts.row,
                          st.colors.text, DT_RIGHT | row_flags);

                RECT life_rc{std::max(m, right - scaled(150.0, s)), top, right - scaled(40.0, s), top + row_h};
                draw_text(hdc, s2ws(row.life), life_rc, st.fonts.row, st.colors.text, DT_RIGHT | row_flags);

                RECT rate_rc{std::max(m, right - scaled(130.0, s)), top, right, top + row_h};
                draw_text(hdc, s2ws(format_rate(row.rate_bps, cfg.ui.unit_mode)), rate_rc, st.fonts.row,
                          st.colors.text, DT_RIGHT | row_flags);
            }
        }

        // Buttons are drawn last so they stay on top.
        bool en = (cfg.ui.language == "en");
        draw_button(hdc, st.refresh_rect, en ? L"Refresh" : L"Aktualisieren", false, st.hover_refresh,
                    st.pressed_refresh, st.fonts.button, s, st.colors);
        draw_button(hdc, st.close_rect, en ? L"Close" : L"Schließen", true, st.hover_close, st.pressed_close,
                    st.fonts.button, s, st.colors);
        draw_button(hdc, st.admin_rect, en ? L"Restart as Admin" : L"Als Admin neu starten", true, st.hover_admin,
                    st.pressed_admin, st.fonts.button, s, st.colors);
    }
    EndPaint(hwnd, &ps);
}

void copy_row_to_clipboard(HWND hwnd, const TopRow& row) {
    if (!OpenClipboard(hwnd)) {
        return;
    }
    EmptyClipboard();
    std::string text = row.name + "\t" + format_written(row.write_bytes, "decimal") + "\t" + row.life + "\t" +
                       format_rate(row.rate_bps, "decimal");
    std::wstring wtext = util::widen_ascii(text);
    size_t bytes = (wtext.size() + 1) * sizeof(wchar_t);
    HGLOBAL hglb = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hglb != nullptr) {
        memcpy(GlobalLock(hglb), wtext.c_str(), bytes);
        GlobalUnlock(hglb);
        SetClipboardData(CF_UNICODETEXT, hglb);
    }
    CloseClipboard();
}

void show_row_context_menu(HWND hwnd, int x, int y, int row_index) {
    if (g_state == nullptr || row_index < 0 ||
        static_cast<size_t>(row_index) >= g_state->rows.size()) {
        return;
    }
    const TopRow& row = g_state->rows[row_index];
    Config cfg;
    bool created = false;
    std::string err;
    config_load_or_create(temp_path::config_path(), cfg, created, err);
    bool en = (cfg.ui.language == "en");

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, kCmdOpenExplorer,
                s2ws(en ? "Open file path in Explorer" : "Dateipfad im Explorer öffnen").c_str());
    AppendMenuW(menu, MF_STRING, kCmdIgnoreProcess,
                s2ws(en ? "Add to ignore list" : "In Ignore-Liste eintragen").c_str());
    AppendMenuW(menu, MF_STRING, kCmdCopyRow, s2ws(en ? "Copy row" : "Zeile kopieren").c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, L"");
    AppendMenuW(menu, MF_STRING, kCmdAdminRelaunch,
                s2ws(en ? "Restart as Admin" : "Als Admin neu starten").c_str());

    SetForegroundWindow(hwnd);
    int chosen =
        TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, hwnd, nullptr);
    DestroyMenu(menu);

    if (chosen == 0) {
        return;
    }
    if (chosen == kCmdOpenExplorer) {
        if (row.exe_path.has_value()) {
            std::wstring wpath = util::widen_ascii(row.exe_path.value());
            // Select the file: explorer /select,<path>
            std::wstring args = L"/select,\"" + wpath + L"\"";
            ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        }
    } else if (chosen == kCmdIgnoreProcess) {
        Config cfg2;
        bool created2 = false;
        if (config_load_or_create(temp_path::config_path(), cfg2, created2, err)) {
            bool already = false;
            for (const auto& ign : cfg2.ui.ignore_processes) {
                if (ign == row.name) {
                    already = true;
                    break;
                }
            }
            if (!already) {
                cfg2.ui.ignore_processes.push_back(row.name);
                write_config(temp_path::config_path(), cfg2, err);
            }
        }
        if (g_state != nullptr) {
            g_state->refresh_data();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    } else if (chosen == kCmdCopyRow) {
        copy_row_to_clipboard(hwnd, row);
    } else if (chosen == kCmdAdminRelaunch) {
        ShellExecuteW(hwnd, L"runas", g_state->exe_path.c_str(), L"--gui", nullptr, SW_SHOWNORMAL);
    }
}

int mouse_x(LPARAM lparam) { return static_cast<int>(static_cast<short>(LOWORD(lparam))); }
int mouse_y(LPARAM lparam) { return static_cast<int>(static_cast<short>(HIWORD(lparam))); }

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    GuiState* st = g_state;
    switch (msg) {
    case WM_CREATE:
        if (st != nullptr) {
            st->hwnd = hwnd;
            st->load_config();
            UINT dpi = GetDpiForWindow(hwnd);
            if (dpi != 0 && dpi != st->dpi) {
                update_dpi(*st, dpi);
            }
            st->refresh_data();
            SetTimer(hwnd, kTimerId, static_cast<UINT>(st->refresh_interval_secs * 1000), nullptr);
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerId);
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        if (st != nullptr) {
            UINT dpi = GetDpiForWindow(hwnd);
            if (dpi != 0 && dpi != st->dpi) {
                update_dpi(*st, dpi);
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case kDpiChangedMsg:
        if (st != nullptr) {
            UINT dpi = HIWORD(wparam);
            update_dpi(*st, dpi);
            const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
            if (suggested != nullptr) {
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                             suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_GETMINMAXINFO:
        if (st != nullptr) {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lparam);
            const double s = static_cast<double>(st->dpi) / 96.0;
            mmi->ptMinTrackSize.x = scaled(680.0, s);
            mmi->ptMinTrackSize.y = scaled(480.0, s);
            return 0;
        }
        break;
    case WM_TIMER:
        if (st != nullptr && wparam == kTimerId) {
            // Reset timer if interval changed.
            Config cfg;
            bool created = false;
            std::string err;
            if (config_load_or_create(temp_path::config_path(), cfg, created, err)) {
                if (cfg.ui.refresh_interval_secs != st->refresh_interval_secs) {
                    st->refresh_interval_secs = cfg.ui.refresh_interval_secs;
                    KillTimer(hwnd, kTimerId);
                    SetTimer(hwnd, kTimerId, static_cast<UINT>(st->refresh_interval_secs * 1000), nullptr);
                }
            }
            st->refresh_data();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_KEYDOWN:
        if (st != nullptr) {
            if (wparam == VK_ESCAPE) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (wparam == VK_F5) {
                st->refresh_data();
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        break;
    case WM_MOUSEMOVE:
        if (st != nullptr) {
            const int x = mouse_x(lparam);
            const int y = mouse_y(lparam);
            bool hover_refresh = (x >= st->refresh_rect.left && x < st->refresh_rect.right &&
                                  y >= st->refresh_rect.top && y < st->refresh_rect.bottom);
            bool hover_close = (x >= st->close_rect.left && x < st->close_rect.right &&
                                y >= st->close_rect.top && y < st->close_rect.bottom);
            bool hover_admin = (x >= st->admin_rect.left && x < st->admin_rect.right &&
                                y >= st->admin_rect.top && y < st->admin_rect.bottom);
            bool changed = false;
            if (hover_refresh != st->hover_refresh) {
                st->hover_refresh = hover_refresh;
                changed = true;
            }
            if (hover_close != st->hover_close) {
                st->hover_close = hover_close;
                changed = true;
            }
            if (hover_admin != st->hover_admin) {
                st->hover_admin = hover_admin;
                changed = true;
            }
            if (st->pressed_refresh && !hover_refresh) {
                st->pressed_refresh = false;
                changed = true;
            }
            if (st->pressed_close && !hover_close) {
                st->pressed_close = false;
                changed = true;
            }
            if (st->pressed_admin && !hover_admin) {
                st->pressed_admin = false;
                changed = true;
            }
            if (!st->tracking) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                if (TrackMouseEvent(&tme)) {
                    st->tracking = true;
                }
            }
            if (changed) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case kMouseLeaveMsg:
        if (st != nullptr) {
            st->tracking = false;
            if (st->hover_refresh || st->hover_close || st->hover_admin) {
                st->hover_refresh = false;
                st->hover_close = false;
                st->hover_admin = false;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (st != nullptr) {
            const int x = mouse_x(lparam);
            const int y = mouse_y(lparam);
            if (x >= st->refresh_rect.left && x < st->refresh_rect.right && y >= st->refresh_rect.top &&
                y < st->refresh_rect.bottom) {
                SetCapture(hwnd);
                st->pressed_refresh = true;
                st->hover_refresh = true;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (x >= st->close_rect.left && x < st->close_rect.right && y >= st->close_rect.top &&
                       y < st->close_rect.bottom) {
                SetCapture(hwnd);
                st->pressed_close = true;
                st->hover_close = true;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (x >= st->admin_rect.left && x < st->admin_rect.right && y >= st->admin_rect.top &&
                       y < st->admin_rect.bottom) {
                SetCapture(hwnd);
                st->pressed_admin = true;
                st->hover_admin = true;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (st != nullptr) {
            const int x = mouse_x(lparam);
            const int y = mouse_y(lparam);
            if (GetCapture() == hwnd) {
                ReleaseCapture();
            }
            bool was_refresh = st->pressed_refresh;
            bool was_close = st->pressed_close;
            bool was_admin = st->pressed_admin;
            st->pressed_refresh = false;
            st->pressed_close = false;
            st->pressed_admin = false;
            bool hover_refresh = (x >= st->refresh_rect.left && x < st->refresh_rect.right &&
                                  y >= st->refresh_rect.top && y < st->refresh_rect.bottom);
            bool hover_close = (x >= st->close_rect.left && x < st->close_rect.right &&
                                y >= st->close_rect.top && y < st->close_rect.bottom);
            bool hover_admin = (x >= st->admin_rect.left && x < st->admin_rect.right &&
                                y >= st->admin_rect.top && y < st->admin_rect.bottom);
            st->hover_refresh = hover_refresh;
            st->hover_close = hover_close;
            st->hover_admin = hover_admin;
            InvalidateRect(hwnd, nullptr, FALSE);
            if (was_refresh && hover_refresh) {
                st->refresh_data();
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (was_close && hover_close) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            } else if (was_admin && hover_admin) {
                ShellExecuteW(hwnd, L"runas", st->exe_path.c_str(), L"--gui", nullptr, SW_SHOWNORMAL);
            }
        }
        return 0;
    case WM_SETCURSOR:
        if (st != nullptr && LOWORD(lparam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            bool over = (pt.x >= st->refresh_rect.left && pt.x < st->refresh_rect.right &&
                         pt.y >= st->refresh_rect.top && pt.y < st->refresh_rect.bottom) ||
                        (pt.x >= st->close_rect.left && pt.x < st->close_rect.right &&
                         pt.y >= st->close_rect.top && pt.y < st->close_rect.bottom) ||
                        (pt.x >= st->admin_rect.left && pt.x < st->admin_rect.right &&
                         pt.y >= st->admin_rect.top && pt.y < st->admin_rect.bottom);
            HCURSOR cursor = over ? LoadCursorW(nullptr, IDC_HAND) : LoadCursorW(nullptr, IDC_ARROW);
            SetCursor(cursor);
            return TRUE;
        }
        break;
    case WM_RBUTTONUP:
    case WM_CONTEXTMENU: {
        if (st != nullptr) {
            POINT pt{};
            if (msg == WM_RBUTTONUP) {
                pt.x = mouse_x(lparam);
                pt.y = mouse_y(lparam);
                ClientToScreen(hwnd, &pt);
            } else {
                // WM_CONTEXTMENU passes screen coords already.
                pt.x = static_cast<int>(static_cast<short>(LOWORD(lparam)));
                pt.y = static_cast<int>(static_cast<short>(HIWORD(lparam)));
                POINT client = pt;
                ScreenToClient(hwnd, &client);
                // Find row under cursor (client coords).
                int hit = -1;
                for (const auto& rh : st->row_hits) {
                    if (client.x >= rh.rect.left && client.x < rh.rect.right &&
                        client.y >= rh.rect.top && client.y < rh.rect.bottom) {
                        hit = static_cast<int>(rh.index);
                        break;
                    }
                }
                if (hit >= 0) {
                    st->right_click_row = hit;
                    show_row_context_menu(hwnd, pt.x, pt.y, hit);
                }
            }
            if (msg == WM_RBUTTONUP) {
                // Find row under cursor (already screen coords in pt).
                POINT client = pt;
                ScreenToClient(hwnd, &client);
                int hit = -1;
                for (const auto& rh : st->row_hits) {
                    if (client.x >= rh.rect.left && client.x < rh.rect.right &&
                        client.y >= rh.rect.top && client.y < rh.rect.bottom) {
                        hit = static_cast<int>(rh.index);
                        break;
                    }
                }
                if (hit >= 0) {
                    st->right_click_row = hit;
                    show_row_context_menu(hwnd, pt.x, pt.y, hit);
                }
            }
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

void set_dpi_awareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 == nullptr) {
        return;
    }
    using SetDpiContextFn = BOOL(WINAPI*)(HANDLE);
    auto fn = reinterpret_cast<SetDpiContextFn>(
        reinterpret_cast<void*>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")));
    if (fn != nullptr) {
        fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(kDpiAwarenessPerMonitorV2)));
    }
}

} // namespace

int run_gui() {
    FreeConsole();
    set_dpi_awareness();

    std::wstring terr;
    temp_path::ensure_temp_root(terr);

    GuiState state;
    UINT dpi = GetDpiForSystem();
    state.dpi = dpi != 0 ? dpi : 96;
    state.fonts = create_fonts(state.dpi);
    state.colors = light_colors();
    state.load_config();

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = LoadIconW(hinst, MAKEINTRESOURCEW(kIdiAppIcon));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"SilentWriteCheckerTopWriters";
    if (RegisterClassExW(&wc) == 0) {
        destroy_fonts(state.fonts);
        return 1;
    }

    // Window size from config (ui.window_width / ui.window_height).
    Config cfg;
    bool created = false;
    std::string err;
    if (config_load_or_create(temp_path::config_path(), cfg, created, err)) {
        int win_w = static_cast<int>(cfg.ui.window_width);
        int win_h = static_cast<int>(cfg.ui.window_height);
        if (win_w < 680) win_w = 680;
        if (win_h < 480) win_h = 480;
        const double s = static_cast<double>(state.dpi) / 96.0;
        win_w = static_cast<int>(std::lround(win_w * s));
        win_h = static_cast<int>(std::lround(win_h * s));
        RECT work{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
            work = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        }
        int x = work.left + ((work.right - work.left) - win_w) / 2;
        int y = work.top + ((work.bottom - work.top) - win_h) / 2;

        g_state = &state;
        HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Top writers", WS_OVERLAPPEDWINDOW, x, y, win_w, win_h,
                                    nullptr, nullptr, hinst, nullptr);
        if (hwnd == nullptr) {
            g_state = nullptr;
            destroy_fonts(state.fonts);
            return 1;
        }
        // Store exe path for admin relaunch.
        wchar_t buf[MAX_PATH * 4];
        DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
        if (n > 0 && n < static_cast<DWORD>(std::size(buf))) {
            state.exe_path.assign(buf, static_cast<size_t>(n));
        }
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        g_state = nullptr;
        destroy_fonts(state.fonts);
        return static_cast<int>(msg.wParam);
    }

    destroy_fonts(state.fonts);
    return 1;
}

} // namespace swc::gui