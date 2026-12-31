#include "gui.hpp"

#include "config.hpp"
#include "temp_path.hpp"
#include "win.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>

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

// Byte length of the first max_chars UTF-8 code points.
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

uint64_t saturating_add(uint64_t a, uint64_t b) { return a > WRITE_SATURATION - b ? WRITE_SATURATION : a + b; }

} // namespace

uint64_t now_filetime() {
    auto now = std::chrono::system_clock::now().time_since_epoch();
    auto ticks = std::chrono::duration_cast<std::chrono::nanoseconds>(now).count();
    if (ticks < 0) {
        return FILETIME_UNIX_EPOCH;
    }
    return static_cast<uint64_t>(ticks / 100) + FILETIME_UNIX_EPOCH;
}

std::vector<Aggregated> aggregate_processes(const std::vector<std::tuple<std::string, uint64_t, double>>& entries) {
    std::map<std::string, Aggregated> by_name;
    for (const auto& entry : entries) {
        const std::string& name = std::get<0>(entry);
        uint64_t write_bytes = std::get<1>(entry);
        double day_bytes = std::get<2>(entry);
        auto it = by_name.find(name);
        if (it == by_name.end()) {
            Aggregated agg;
            agg.name = name;
            agg.write_bytes = write_bytes;
            agg.day_bytes = day_bytes;
            agg.processes = 1;
            by_name.emplace(name, std::move(agg));
        } else {
            it->second.write_bytes = saturating_add(it->second.write_bytes, write_bytes);
            it->second.day_bytes += day_bytes;
            ++it->second.processes;
        }
    }
    std::vector<Aggregated> out;
    out.reserve(by_name.size());
    for (auto& kv : by_name) {
        out.push_back(std::move(kv.second));
    }
    std::sort(out.begin(), out.end(), [](const Aggregated& a, const Aggregated& b) {
        if (a.write_bytes != b.write_bytes) {
            return a.write_bytes > b.write_bytes;
        }
        return a.name < b.name;
    });
    return out;
}

std::vector<Aggregated> aggregate_snapshot(const std::vector<collector::ProcessWrite>& samples, uint64_t now_ft) {
    std::vector<std::tuple<std::string, uint64_t, double>> entries;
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
        entries.emplace_back(sample.name, sample.write_bytes, day_bytes);
    }
    return aggregate_processes(entries);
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

std::string format_written(uint64_t bytes) {
    static const char* const kUnits[5] = {"B", "KB", "MB", "GB", "TB"};
    if (bytes < 1000) {
        return std::to_string(bytes) + " B";
    }
    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= 1000.0 && unit + 1 < 5) {
        value /= 1000.0;
        ++unit;
    }
    // "999.96 MB" is shown as "1.0 GB", never "1000.0 MB".
    if (unit + 1 < 5 && std::round(value * 10.0) >= 10000.0) {
        value /= 1000.0;
        ++unit;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.1f %s", value, kUnits[unit]);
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
                                       uint64_t now_ft, size_t limit) {
    std::vector<Aggregated> aggregated = aggregate_snapshot(samples, now_ft);
    if (aggregated.size() > limit) {
        aggregated.resize(limit);
    }
    std::vector<TopRow> rows;
    rows.reserve(aggregated.size());
    for (const auto& agg : aggregated) {
        TopRow row;
        row.name = agg.name;
        row.write_bytes = agg.write_bytes;
        row.day_bytes = agg.day_bytes;
        row.processes = agg.processes;
        row.life = format_ssd_life(ssd_percent_per_year(agg.day_bytes, rated_tbw_bytes));
        rows.push_back(std::move(row));
    }
    return rows;
}

// ---------------------------------------------------------------------------
// Win32 window
// ---------------------------------------------------------------------------

namespace {

constexpr UINT_PTR kTimerId = 1;
constexpr UINT kTimerMs = 5000;
constexpr int kIdiAppIcon = 101;

constexpr COLORREF kColorBg = RGB(0xF7, 0xF9, 0xFC);
constexpr COLORREF kColorTitle = RGB(0x1D, 0x4E, 0xD8);
constexpr COLORREF kColorText = RGB(0x1F, 0x29, 0x37);
constexpr COLORREF kColorMuted = RGB(0x5B, 0x6B, 0x82);
constexpr COLORREF kColorFooter = RGB(0x66, 0x70, 0x85);
constexpr COLORREF kColorSeparator = RGB(0xE2, 0xE8, 0xF0);
constexpr COLORREF kColorTrack = RGB(0xE7, 0xEE, 0xF3);
constexpr COLORREF kColorTeal = RGB(0x16, 0xA3, 0x7A);
constexpr COLORREF kColorPrimary = RGB(0x1D, 0x4E, 0xD8);
constexpr COLORREF kColorPrimaryHover = RGB(0x1E, 0x40, 0xAF);
constexpr COLORREF kColorPrimaryPressed = RGB(0x1E, 0x3A, 0x8A);
constexpr COLORREF kColorBtnBorder = RGB(0xCB, 0xD5, 0xE1);
constexpr COLORREF kColorBtnHover = RGB(0xF1, 0xF5, 0xF9);
constexpr COLORREF kColorBtnPressed = RGB(0xE2, 0xE8, 0xF0);
constexpr COLORREF kColorWhite = RGB(0xFF, 0xFF, 0xFF);

constexpr UINT kDpiChangedMsg = 0x02E0;
constexpr UINT kMouseLeaveMsg = 0x02A3;
constexpr int kDpiAwarenessPerMonitorV2 = -4;

const wchar_t* const kFooterText =
    L"SSD life/year is an estimate: how much of a typical 1 TB drive's rated life this pace would use in a year. "
    L"Smaller drives wear faster. Writing a lot is not a fault by itself, and what programs write to files is not "
    L"exactly what the SSD writes.";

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

enum class UiButton { Refresh, Close };

struct GuiState {
    HWND hwnd = nullptr;
    UINT dpi = 96;
    Fonts fonts;
    std::vector<Aggregated> aggregated;
    uint64_t max_bytes = 0;
    uint64_t rated_tbw_bytes = 600000000000000ULL;
    std::optional<UiButton> hover;
    std::optional<UiButton> pressed;
    bool tracking = false;
    RECT refresh_rect{};
    RECT close_rect{};

    void refresh_data() {
        Config cfg;
        bool created = false;
        std::string err;
        uint64_t rated = (Config{}).rated_tbw_bytes;
        if (config_load_or_create(temp_path::config_path(), cfg, created, err)) {
            rated = cfg.rated_tbw_bytes;
        }
        if (rated == 0) {
            rated = 1;
        }
        auto snapshot = collector::process_write_snapshot();
        aggregated = aggregate_snapshot(snapshot.first, now_filetime());
        max_bytes = aggregated.empty() ? 0 : aggregated.front().write_bytes;
        rated_tbw_bytes = rated;
    }

    std::optional<UiButton> hit_button(int x, int y) const {
        if (x >= close_rect.left && x < close_rect.right && y >= close_rect.top && y < close_rect.bottom) {
            return UiButton::Close;
        }
        if (x >= refresh_rect.left && x < refresh_rect.right && y >= refresh_rect.top && y < refresh_rect.bottom) {
            return UiButton::Refresh;
        }
        return std::nullopt;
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

int scaled(double v, double s) { return static_cast<int>(std::lround(v * s)); }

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

void draw_button(HDC hdc, const RECT& rect, const wchar_t* label, bool primary, bool hovered, bool pressed,
                 HFONT font, double s) {
    COLORREF fill = kColorWhite;
    COLORREF border = kColorBtnBorder;
    COLORREF text_color = kColorText;
    if (primary) {
        fill = pressed ? kColorPrimaryPressed : (hovered ? kColorPrimaryHover : kColorPrimary);
        border = fill;
        text_color = kColorWhite;
    } else {
        fill = pressed ? kColorBtnPressed : (hovered ? kColorBtnHover : kColorWhite);
    }
    fill_round_rect(hdc, rect, scaled(8.0, s), fill, border);
    draw_text(hdc, label, rect, font, text_color, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

void draw_content(HDC hdc, int w, int h, GuiState& st) {
    const double s = static_cast<double>(st.dpi) / 96.0;
    const int m = scaled(28.0, s);
    const int right = w - m;
    const int inner_w = std::max(1, right - m);

    // Header
    const int title_y = m - scaled(4.0, s);
    const int title_h = scaled(36.0, s);
    RECT title_rect{m, title_y, right, title_y + title_h};
    draw_text(hdc, L"Most written in the last 7 days", title_rect, st.fonts.title, kColorTitle,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    const int sub_y = title_y + title_h;
    const int sub_h = scaled(20.0, s);
    RECT sub_rect{m, sub_y, right, sub_y + sub_h};
    draw_text(hdc, L"Current snapshot / process I/O since start - no 7-day history recorded yet", sub_rect,
              st.fonts.subtitle, kColorMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    // Column geometry
    const int name_w = static_cast<int>(inner_w * 0.28);
    const int bar_x = m + static_cast<int>(inner_w * 0.30);
    const int bar_w = static_cast<int>(inner_w * 0.34);
    const int written_right = m + static_cast<int>(inner_w * 0.80);

    // Column headers
    const int col_y = sub_y + sub_h + scaled(14.0, s);
    const int col_h = scaled(18.0, s);
    const UINT col_flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    RECT col_process{m, col_y, m + name_w, col_y + col_h};
    draw_text(hdc, L"Process", col_process, st.fonts.column, kColorMuted, DT_LEFT | col_flags);
    if (bar_w > scaled(40.0, s)) {
        RECT col_bar{bar_x, col_y, bar_x + bar_w, col_y + col_h};
        draw_text(hdc, L"Write volume", col_bar, st.fonts.column, kColorMuted, DT_LEFT | col_flags);
    }
    RECT col_written{std::max(0, written_right - scaled(220.0, s)), col_y, written_right, col_y + col_h};
    draw_text(hdc, L"Written", col_written, st.fonts.column, kColorMuted, DT_RIGHT | col_flags);
    RECT col_life{std::max(0, right - scaled(220.0, s)), col_y, right, col_y + col_h};
    draw_text(hdc, L"SSD life/year", col_life, st.fonts.column, kColorMuted, DT_RIGHT | col_flags);

    const int sep_y = col_y + col_h + scaled(6.0, s);
    RECT sep{m, sep_y, right, sep_y + 1};
    fill_rect(hdc, sep, kColorSeparator);

    // Buttons (bottom right)
    const int btn_h = scaled(34.0, s);
    const int btn_w = scaled(104.0, s);
    const int btn_gap = scaled(10.0, s);
    const int btn_y = h - m - btn_h;
    st.close_rect = RECT{right - btn_w, btn_y, right, btn_y + btn_h};
    st.refresh_rect = RECT{st.close_rect.left - btn_gap - btn_w, btn_y, st.close_rect.left - btn_gap,
                           btn_y + btn_h};

    // Footer explanation above the buttons
    const int footer_h = measure_text_height(hdc, kFooterText, inner_w, st.fonts.footer);
    const int footer_bottom = btn_y - scaled(12.0, s);
    const int footer_top = footer_bottom - footer_h;
    RECT footer_rect{m, footer_top, right, footer_bottom};
    draw_text(hdc, kFooterText, footer_rect, st.fonts.footer, kColorFooter,
              DT_LEFT | DT_WORDBREAK | DT_TOP | DT_NOPREFIX);

    // Rows
    const int rows_top = sep_y + scaled(8.0, s);
    const int rows_bottom = footer_top - scaled(12.0, s);
    const int row_h = scaled(30.0, s);
    const size_t visible =
        (row_h > 0 && rows_bottom > rows_top) ? static_cast<size_t>((rows_bottom - rows_top) / row_h) : 0;

    if (st.aggregated.empty()) {
        RECT empty{m, rows_top, right, rows_top + row_h * 2};
        draw_text(hdc, L"No process write data available.", empty, st.fonts.row, kColorMuted,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else if (visible > 0) {
        const double row_px = 14.0 * s;
        const size_t max_chars = static_cast<size_t>(std::max(4.0, std::floor(static_cast<double>(name_w) /
                                                                               (row_px * 0.58))));
        const int bar_h = std::max(4, scaled(10.0, s));
        const UINT row_flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
        const size_t count = std::min(visible, st.aggregated.size());

        for (size_t i = 0; i < count; ++i) {
            const Aggregated& row = st.aggregated[i];
            const int top = rows_top + static_cast<int>(i) * row_h;
            const int center = top + row_h / 2;

            RECT name_rc{m, top, m + name_w, top + row_h};
            draw_text(hdc, win::utf8_to_wide(truncate_name(row.name, max_chars)), name_rc, st.fonts.row,
                      kColorText, DT_LEFT | row_flags);

            RECT track{bar_x, center - bar_h / 2, bar_x + bar_w, center - bar_h / 2 + bar_h};
            fill_round_rect(hdc, track, bar_h / 2, kColorTrack, std::nullopt);
            if (st.max_bytes > 0 && row.write_bytes > 0 && bar_w > 0) {
                double ratio = static_cast<double>(row.write_bytes) / static_cast<double>(st.max_bytes);
                int fill_w = static_cast<int>(std::lround(static_cast<double>(bar_w) * ratio));
                fill_w = std::max(bar_h, std::min(bar_w, fill_w));
                RECT fill{bar_x, track.top, bar_x + fill_w, track.bottom};
                fill_round_rect(hdc, fill, bar_h / 2, kColorTeal, std::nullopt);
            }

            RECT written_rc{std::max(m, written_right - scaled(200.0, s)), top, written_right, top + row_h};
            draw_text(hdc, win::utf8_to_wide(format_written(row.write_bytes)), written_rc, st.fonts.row,
                      kColorText, DT_RIGHT | row_flags);

            std::string life = format_ssd_life(ssd_percent_per_year(row.day_bytes, st.rated_tbw_bytes));
            RECT life_rc{std::max(m, right - scaled(180.0, s)), top, right, top + row_h};
            draw_text(hdc, win::utf8_to_wide(life), life_rc, st.fonts.row, kColorText, DT_RIGHT | row_flags);
        }
    }

    // Buttons are drawn last so they stay on top.
    draw_button(hdc, st.refresh_rect, L"Refresh", false, st.hover == UiButton::Refresh,
                st.pressed == UiButton::Refresh, st.fonts.button, s);
    draw_button(hdc, st.close_rect, L"Close", true, st.hover == UiButton::Close, st.pressed == UiButton::Close,
                st.fonts.button, s);
}

void paint(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w > 0 && h > 0 && g_state != nullptr) {
        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = mem != nullptr ? CreateCompatibleBitmap(hdc, w, h) : nullptr;
        if (mem != nullptr && bmp != nullptr) {
            HGDIOBJ old = SelectObject(mem, bmp);
            draw_content(mem, w, h, *g_state);
            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        } else {
            if (bmp != nullptr) {
                DeleteObject(bmp);
            }
            if (mem != nullptr) {
                DeleteDC(mem);
            }
            draw_content(hdc, w, h, *g_state);
        }
    }
    EndPaint(hwnd, &ps);
}

int mouse_x(LPARAM lparam) { return static_cast<int>(static_cast<short>(LOWORD(lparam))); }
int mouse_y(LPARAM lparam) { return static_cast<int>(static_cast<short>(HIWORD(lparam))); }

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    GuiState* st = g_state;
    switch (msg) {
    case WM_CREATE:
        if (st != nullptr) {
            st->hwnd = hwnd;
            UINT dpi = GetDpiForWindow(hwnd);
            if (dpi != 0 && dpi != st->dpi) {
                update_dpi(*st, dpi);
            }
            st->refresh_data();
            SetTimer(hwnd, kTimerId, kTimerMs, nullptr);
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
            auto hit = st->hit_button(x, y);
            bool changed = false;
            if (hit != st->hover) {
                st->hover = hit;
                changed = true;
            }
            if (st->pressed.has_value() && hit != st->pressed) {
                st->pressed.reset();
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
            st->hover.reset();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (st != nullptr) {
            const int x = mouse_x(lparam);
            const int y = mouse_y(lparam);
            auto hit = st->hit_button(x, y);
            if (hit.has_value()) {
                SetCapture(hwnd);
                st->pressed = hit;
                st->hover = hit;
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
            auto pressed = st->pressed;
            st->pressed.reset();
            st->hover = st->hit_button(x, y);
            InvalidateRect(hwnd, nullptr, FALSE);
            if (pressed.has_value() && st->hover == pressed) {
                if (*pressed == UiButton::Close) {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                } else {
                    st->refresh_data();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
        }
        return 0;
    case WM_SETCURSOR:
        if (st != nullptr && LOWORD(lparam) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            HCURSOR cursor = st->hit_button(pt.x, pt.y).has_value() ? LoadCursorW(nullptr, IDC_HAND)
                                                                    : LoadCursorW(nullptr, IDC_ARROW);
            SetCursor(cursor);
            return TRUE;
        }
        break;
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

    RECT work{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
        work = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    const double s = static_cast<double>(state.dpi) / 96.0;
    const int win_w = scaled(920.0, s);
    const int win_h = scaled(700.0, s);
    const int x = work.left + ((work.right - work.left) - win_w) / 2;
    const int y = work.top + ((work.bottom - work.top) - win_h) / 2;

    g_state = &state;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"Top writers", WS_OVERLAPPEDWINDOW, x, y, win_w, win_h,
                                nullptr, nullptr, hinst, nullptr);
    if (hwnd == nullptr) {
        g_state = nullptr;
        destroy_fonts(state.fonts);
        return 1;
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

} // namespace swc::gui
