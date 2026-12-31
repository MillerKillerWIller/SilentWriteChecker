#include "tray.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "collector.hpp"
#include "config.hpp"
#include "log.hpp"
#include "report.hpp"
#include "temp_path.hpp"
#include "util.hpp"

namespace swc::tray {

namespace {

constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr UINT kTimerMs = 1000;
constexpr UINT kIdiAppIcon = 101;

constexpr int kCmdOpenGui = 1;
constexpr int kCmdTogglePause = 2;
constexpr int kCmdScanNow = 3;
constexpr int kCmdExit = 4;

constexpr double kFlushIntervalSecs = 5.0;
constexpr double kSustainedSpanSecs = 60.0;

const wchar_t* kClassName = L"SilentWriteCheckerTray";
const wchar_t* kWindowTitle = L"SilentWriteChecker Tray";

constexpr UINT kNimAdd = 0x00000000;
constexpr UINT kNimModify = 0x00000001;
constexpr UINT kNimDelete = 0x00000002;

constexpr UINT kNifMessage = 0x00000001;
constexpr UINT kNifIcon = 0x00000002;
constexpr UINT kNifTip = 0x00000004;
constexpr UINT kNifInfo = 0x00000010;

constexpr UINT kNiifInfo = 0x00000001;
constexpr UINT kNiifWarning = 0x00000002;

constexpr UINT kWmRButtonUp = 0x0205;
constexpr UINT kWmContextMenu = 0x007B;
constexpr UINT kWmLButtonDblClk = 0x0203;

UINT TRAY_CALLBACK_MESSAGE = kTrayCallbackMessage;
UINT TIMER_MS = kTimerMs;
UINT IDI_APP_ICON = kIdiAppIcon;

bool show_de(const Config& cfg) { return cfg.ui.language == "de"; }

std::string tooltip_text(double bps) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "SilentWriteChecker: %s", util::human_rate(bps).c_str());
    return buf;
}

std::string balloon_text(const std::string& name, double rate, double threshold, const Config& cfg) {
    char buf[260];
    if (show_de(cfg)) {
        std::snprintf(buf, sizeof(buf),
            "%s schreibt seit ueber 60 s mit %.1f MB/s (Grenze %.1f MB/s). SilentWriteChecker beendet oder bremst keine Programme.",
            name.c_str(), rate / 1e6, threshold / 1e6);
    } else {
        std::snprintf(buf, sizeof(buf),
            "%s has been writing at %.1f MB/s for over 60 s (limit %.1f MB/s). SilentWriteChecker does not stop or throttle any program.",
            name.c_str(), rate / 1e6, threshold / 1e6);
    }
    return buf;
}

std::wstring widen(const std::string& s) {
    return util::widen_ascii(s);
}

HICON load_app_icon(HINSTANCE hinst) {
    return static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(kIdiAppIcon), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
}

bool notify_icon(HWND hwnd, DWORD msg, HICON icon, const std::wstring& tip, const std::wstring& info,
                 const std::wstring& info_title, DWORD info_flags) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = IDI_APP_ICON;
    nid.uFlags = kNifMessage | kNifIcon | kNifTip;
    nid.uCallbackMessage = TRAY_CALLBACK_MESSAGE;
    nid.hIcon = icon;
    if (!tip.empty()) {
        wcsncpy_s(nid.szTip, sizeof(nid.szTip) / sizeof(nid.szTip[0]), tip.c_str(), _TRUNCATE);
    }
    if (msg == kNimAdd || msg == kNimModify) {
        if (!info.empty()) {
            nid.uFlags |= kNifInfo;
            wcsncpy_s(nid.szInfo, sizeof(nid.szInfo) / sizeof(nid.szInfo[0]), info.c_str(), _TRUNCATE);
            wcsncpy_s(nid.szInfoTitle, sizeof(nid.szInfoTitle) / sizeof(nid.szInfoTitle[0]), info_title.c_str(), _TRUNCATE);
            nid.dwInfoFlags = info_flags;
        }
    }
    return Shell_NotifyIconW(msg, &nid) == TRUE;
}

bool delete_icon(HWND hwnd) {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = IDI_APP_ICON;
    return Shell_NotifyIconW(kNimDelete, &nid) == TRUE;
}

int64_t current_day() {
    return static_cast<int64_t>(util::now_unix_secs() / 86400);
}

} // namespace

struct TrayState {
    Config cfg;
    Logger logger;
    rolling::RollingWindow rolling;
    bool paused = false;
    std::map<std::string, uint64_t> pending;
    int64_t day = current_day();
    uint64_t last_flush = util::now_unix_secs();
    uint64_t last_alert = 0;
    bool alerted_this_tick = false;
    std::string exe_path;
    HICON icon = nullptr;
};

void flush_pending(TrayState& state, uint64_t now_u, std::string& err) {
    if (state.pending.empty()) {
        return;
    }
    std::vector<std::pair<std::string, uint64_t>> flush_deltas(state.pending.begin(), state.pending.end());
    std::string today = util::date_utc(now_u);
    std::vector<std::string> ignore;
    for (const auto& n : state.cfg.ui.ignore_processes) {
        ignore.push_back(n);
    }
    history::record_deltas(history::history_dir(), today, flush_deltas, ignore, err);
    state.pending.clear();
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    switch (msg) {
        case WM_CREATE: {
            CREATESTRUCTW* cs = reinterpret_cast<CREATESTRUCTW*>(lparam);
            TrayState* state = reinterpret_cast<TrayState*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            state->icon = load_app_icon(reinterpret_cast<HINSTANCE>(GetModuleHandleW(nullptr)));
            notify_icon(hwnd, kNimAdd, state->icon, widen(tooltip_text(0.0)), L"", L"", 0);
            SetTimer(hwnd, 1, TIMER_MS, nullptr);
            return 0;
        }
        case WM_TIMER: {
            TrayState* state = reinterpret_cast<TrayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (!state) return 0;
            double now = util::now_unix();
            uint64_t now_u = util::now_unix_secs();
            int64_t day = current_day();

            if (day != state->day) {
                state->day = day;
                state->pending.clear();
                state->alerted_this_tick = false;
            }

            uint32_t inaccessible = 0;
            auto result = collector::process_write_snapshot();
            const std::vector<collector::ProcessWrite>& samples = result.first;
            (void)inaccessible;

            std::vector<std::pair<std::string, uint64_t>> totals;
            totals.reserve(samples.size());
            for (const auto& s : samples) {
                totals.push_back({s.name, s.write_bytes});
            }

            std::vector<std::pair<std::string, uint64_t>> deltas = state->rolling.observe(now, totals);

            for (const auto& d : deltas) {
                if (d.second == 0) continue;
                if (state->cfg.ui.is_ignored(d.first)) continue;
                state->pending[d.first] += d.second;
            }

            double sum_rate_60 = 0.0;
            for (const auto& stat : state->rolling.stats(now)) {
                if (!state->cfg.ui.is_ignored(stat.name)) {
                    sum_rate_60 += stat.rate_60;
                }
            }
            std::wstring tip = widen(tooltip_text(sum_rate_60));
            notify_icon(hwnd, kNimModify, state->icon, tip, L"", L"", 0);

            double threshold = state->cfg.process_write_rate_alert_bytes_per_sec;
            auto sustained = state->rolling.sustained_over(now, threshold, kSustainedSpanSecs);
            bool cooldown_ok = (state->last_alert == 0) ||
                               (now_u - state->last_alert >= state->cfg.ui.alert_cooldown_secs);
            if (cooldown_ok && !sustained.empty()) {
                for (const auto& stat : sustained) {
                    if (state->cfg.ui.is_ignored(stat.name)) continue;
                    std::string body = balloon_text(stat.name, stat.rate_60, threshold, state->cfg);
                    notify_icon(hwnd, kNimModify, state->icon, tip, widen(body),
                                widen(std::string("SilentWriteChecker")), kNiifWarning);
                    state->last_alert = now_u;
                    break;
                }
            }

            if (now_u - state->last_flush >= static_cast<uint64_t>(kFlushIntervalSecs)) {
                std::string err;
                flush_pending(*state, now_u, err);
                state->last_flush = now_u;
            }
            return 0;
        }
        case WM_COMMAND: {
            int cmd = LOWORD(wparam);
            TrayState* state = reinterpret_cast<TrayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (!state) return 0;
            switch (cmd) {
                case kCmdOpenGui:
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    {
                        std::wstring exe = util::widen_ascii(state->exe_path);
                        STARTUPINFOW si{};
                        si.cb = sizeof(si);
                        PROCESS_INFORMATION pi{};
                        if (CreateProcessW(exe.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                            CloseHandle(pi.hProcess);
                            CloseHandle(pi.hThread);
                        }
                    }
                    return 0;
                case kCmdTogglePause:
                    state->paused = !state->paused;
                    if (!state->paused) {
                        state->rolling.reset();
                    }
                    return 0;
                case kCmdScanNow: {
                    std::string err;
                    collector::Session session;
                    SampleReport report = collector::take_sample(session, state->cfg);
                    std::vector<std::wstring> written;
                    if (!report::write_reports(report, state->cfg, temp_path::temp_root(), {"tray-scan"},
                                               written, err)) {
                        state->logger.error("tray scan: " + err);
                    }
                    std::wstring wmsg = widen(std::string("Tray scan completed."));
                    notify_icon(hwnd, kNimModify, state->icon, widen(tooltip_text(0.0)), wmsg,
                                widen(std::string("SilentWriteChecker")), kNiifInfo);
                    return 0;
                }
                case kCmdExit:
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                    return 0;
                default:
                    return DefWindowProcW(hwnd, msg, wparam, lparam);
            }
        }
        case kTrayCallbackMessage: {
            UINT uMsg = LOWORD(lparam);
            TrayState* state = reinterpret_cast<TrayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (!state) return 0;
            switch (uMsg) {
                case kWmRButtonUp:
                case kWmContextMenu: {
                    HMENU menu = CreatePopupMenu();
                    AppendMenuW(menu, MF_STRING, kCmdOpenGui,
                                widen(std::string(show_de(state->cfg) ? "Top writers öffnen" : "Top writers open")).c_str());
                    AppendMenuW(menu, MF_STRING, kCmdTogglePause,
                                widen(std::string(show_de(state->cfg)
                                                          ? (state->paused ? "Fortsetzen" : "Pause")
                                                          : (state->paused ? "Resume" : "Pause"))).c_str());
                    AppendMenuW(menu, MF_STRING, kCmdScanNow,
                                widen(std::string(show_de(state->cfg) ? "Scan jetzt" : "Scan now")).c_str());
                    AppendMenuW(menu, MF_SEPARATOR, 0, L"");
                    AppendMenuW(menu, MF_STRING, kCmdExit,
                                widen(std::string(show_de(state->cfg) ? "Beenden" : "Exit")).c_str());
                    POINT pt{};
                    GetCursorPos(&pt);
                    SetForegroundWindow(hwnd);
                    int chosen = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, hwnd, nullptr);
                    DestroyMenu(menu);
                    if (chosen) {
                        PostMessageW(hwnd, WM_COMMAND, chosen, 0);
                    }
                    return 0;
                }
                case kWmLButtonDblClk:
                    PostMessageW(hwnd, WM_COMMAND, kCmdOpenGui, 0);
                    return 0;
                default:
                    return DefWindowProcW(hwnd, msg, wparam, lparam);
            }
        }
        case WM_CLOSE: {
            TrayState* state = reinterpret_cast<TrayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (state) {
                std::string err;
                flush_pending(*state, state->last_flush ? state->last_flush : util::now_unix_secs(), err);
                delete_icon(hwnd);
            }
            DestroyWindow(hwnd);
            return 0;
        }
        case WM_DESTROY: {
            TrayState* state = reinterpret_cast<TrayState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (state && state->icon) {
                DestroyIcon(state->icon);
            }
            PostQuitMessage(0);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

bool run_tray(const std::wstring* config_path, std::string& err) {
    ::FreeConsole();
    HINSTANCE hinst = reinterpret_cast<HINSTANCE>(GetModuleHandleW(nullptr));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = load_app_icon(hinst);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    if (!RegisterClassExW(&wc)) {
        err = "cannot register tray window class";
        return false;
    }

    HWND hwnd = CreateWindowExW(0, kClassName, kWindowTitle, WS_OVERLAPPEDWINDOW, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, hinst, nullptr);
    if (!hwnd) {
        err = "cannot create tray message window";
        return false;
    }

    TrayState* state = new TrayState();
    std::wstring exe_wide(MAX_PATH * 4, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, &exe_wide[0], static_cast<DWORD>(exe_wide.size()));
    if (n == 0 || n >= exe_wide.size()) {
        err = "cannot determine current executable path";
        delete state;
        return false;
    }
    exe_wide.resize(static_cast<size_t>(n));
    int needed = WideCharToMultiByte(CP_UTF8, 0, exe_wide.c_str(), static_cast<int>(n), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        err = "cannot determine current executable path";
        delete state;
        return false;
    }
    state->exe_path.resize(static_cast<size_t>(needed));
    WideCharToMultiByte(CP_UTF8, 0, exe_wide.c_str(), static_cast<int>(n), &state->exe_path[0], needed, nullptr, nullptr);

    bool created = false;
    std::wstring cfg_path = config_path ? *config_path : temp_path::config_path();
    if (!config_load_or_create(cfg_path, state->cfg, created, err)) {
        delete state;
        return false;
    }

    std::wstring log_dir = temp_path::temp_subdir(L"logs");
    if (!Logger::create(state->cfg.log_level, log_dir, state->logger, err)) {
        delete state;
        return false;
    }

    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    (void)hinst;
    return true;
}

} // namespace swc::tray