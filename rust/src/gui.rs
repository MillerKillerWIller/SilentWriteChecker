//! Native Win32/GDI "Top writers" window (no external crates).
//!
//! Opened when SilentWriteChecker is started without arguments or with
//! `--gui`. All CLI paths in `main.rs` bypass this module entirely.
#![allow(non_snake_case, dead_code)]

use std::cell::RefCell;
use std::collections::BTreeMap;
use std::ffi::c_void;
use std::path::Path;
use std::ptr;
use std::time::{SystemTime, UNIX_EPOCH};

use crate::collector::{self, ProcessWrite};
use crate::config::{Config, UiConfig, write_config};
use crate::history;
use crate::rolling::{RollingWindow};
use crate::temp_path;
use crate::util;

type HWND = *mut c_void;
type HINSTANCE = *mut c_void;
type HICON = *mut c_void;
type HFONT = *mut c_void;
type HDC = *mut c_void;
type HBITMAP = *mut c_void;
type HBRUSH = *mut c_void;
type HPEN = *mut c_void;
type HGDIOBJ = *mut c_void;
type HMENU = *mut c_void;
type WPARAM = usize;
type LPARAM = isize;
type LRESULT = isize;

// Window styles / messages
const WS_OVERLAPPEDWINDOW: u32 = 0x00CF_0000;
const SW_SHOW: i32 = 5;
const WM_CREATE: u32 = 0x0001;
const WM_DESTROY: u32 = 0x0002;
const WM_SIZE: u32 = 0x0005;
const WM_PAINT: u32 = 0x000F;
const WM_CLOSE: u32 = 0x0010;
const WM_ERASEBKGND: u32 = 0x0014;
const WM_SETCURSOR: u32 = 0x0020;
const WM_GETMINMAXINFO: u32 = 0x0024;
const WM_KEYDOWN: u32 = 0x0100;
const WM_TIMER: u32 = 0x0113;
const WM_MOUSEMOVE: u32 = 0x0200;
const WM_LBUTTONDOWN: u32 = 0x0201;
const WM_LBUTTONUP: u32 = 0x0202;
const WM_MOUSELEAVE: u32 = 0x02A3;
const WM_DPICHANGED: u32 = 0x02E0;
const WM_RBUTTONUP: u32 = 0x0205;
const WM_CONTEXTMENU: u32 = 0x007B;
const WM_COMMAND: u32 = 0x0111;

const VK_ESCAPE: usize = 0x1B;
const VK_F5: usize = 0x74;

// DrawText flags
const DT_LEFT: u32 = 0x0000;
const DT_RIGHT: u32 = 0x0002;
const DT_VCENTER: u32 = 0x0004;
const DT_TOP: u32 = 0x0000;
const DT_SINGLELINE: u32 = 0x0020;
const DT_WORDBREAK: u32 = 0x0010;
const DT_NOPREFIX: u32 = 0x0800;
const DT_CENTER: u32 = 0x0001;
const DT_CALCRECT: u32 = 0x0400;

const SPI_GETWORKAREA: u32 = 0x0030;
const SWP_NOZORDER: u32 = 0x0004;
const SWP_NOACTIVATE: u32 = 0x0010;
const SRCCOPY: u32 = 0x00CC_0020;
const TME_LEAVE: u32 = 0x0002;
const IDC_ARROW: usize = 32512;
const IDC_HAND: usize = 32649;
const IDI_APP_ICON: usize = 101;
const TIMER_ID: usize = 1;

// Menu command IDs
const CMD_OPEN_EXPLORER: usize = 1001;
const CMD_IGNORE_PROCESS: usize = 1002;
const CMD_COPY_ROW: usize = 1003;
const CMD_ADMIN_RELAUNCH: usize = 1004;

const DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2: isize = -4;
const CLEARTYPE_QUALITY: u32 = 5;

// Palette (COLORREF = 0x00BBGGRR)
const fn rgb(r: u32, g: u32, b: u32) -> u32 {
    r | (g << 8) | (b << 16)
}

const COLOR_TEAL: u32 = rgb(0x16, 0xA3, 0x7A);
const COLOR_PRIMARY: u32 = rgb(0x1D, 0x4E, 0xD8);
const COLOR_PRIMARY_HOVER: u32 = rgb(0x1E, 0x40, 0xAF);
const COLOR_PRIMARY_PRESSED: u32 = rgb(0x1E, 0x3A, 0x8A);
const COLOR_BTN_BORDER: u32 = rgb(0xCB, 0xD5, 0xE1);
const COLOR_BTN_HOVER: u32 = rgb(0xF1, 0xF5, 0xF9);
const COLOR_BTN_PRESSED: u32 = rgb(0xE2, 0xE8, 0xF0);
const COLOR_WHITE: u32 = rgb(0xFF, 0xFF, 0xFF);

// Light theme defaults
const COLOR_BG_LIGHT: u32 = rgb(0xF7, 0xF9, 0xFC);
const COLOR_TITLE_LIGHT: u32 = rgb(0x1D, 0x4E, 0xD8);
const COLOR_TEXT_LIGHT: u32 = rgb(0x1F, 0x29, 0x37);
const COLOR_MUTED_LIGHT: u32 = rgb(0x5B, 0x6B, 0x82);
const COLOR_FOOTER_LIGHT: u32 = rgb(0x66, 0x70, 0x85);
const COLOR_SEPARATOR_LIGHT: u32 = rgb(0xE2, 0xE8, 0xF0);
const COLOR_TRACK_LIGHT: u32 = rgb(0xE7, 0xEE, 0xF3);

// Dark theme
const COLOR_BG_DARK: u32 = rgb(0x1E, 0x1E, 0x2E);
const COLOR_TITLE_DARK: u32 = rgb(0x60, 0xA5, 0xFA);
const COLOR_TEXT_DARK: u32 = rgb(0xE0, 0xE0, 0xE0);
const COLOR_MUTED_DARK: u32 = rgb(0xA0, 0xA0, 0xB0);
const COLOR_FOOTER_DARK: u32 = rgb(0x90, 0x90, 0xA0);
const COLOR_SEPARATOR_DARK: u32 = rgb(0x3A, 0x3A, 0x4A);
const COLOR_TRACK_DARK: u32 = rgb(0x2A, 0x2A, 0x3A);

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Rect {
    left: i32,
    top: i32,
    right: i32,
    bottom: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Point {
    x: i32,
    y: i32,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct MinMaxInfo {
    ptReserved: Point,
    ptMaxSize: Point,
    ptMaxPosition: Point,
    ptMinTrackSize: Point,
    ptMaxTrackSize: Point,
}

#[repr(C)]
struct WndClassExW {
    cbSize: u32,
    style: u32,
    lpfnWndProc: Option<unsafe extern "system" fn(HWND, u32, WPARAM, LPARAM) -> LRESULT>,
    cbClsExtra: i32,
    cbWndExtra: i32,
    hInstance: HINSTANCE,
    hIcon: HICON,
    hCursor: HICON,
    hbrBackground: HBRUSH,
    lpszMenuName: *const u16,
    lpszClassName: *const u16,
    hIconSm: HICON,
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct PaintStruct {
    hdc: HDC,
    fErase: i32,
    rcPaint: Rect,
    fRestore: i32,
    fIncUpdate: i32,
    rgbReserved: [u8; 32],
}

#[repr(C)]
struct Msg {
    hwnd: HWND,
    message: u32,
    wParam: WPARAM,
    lParam: LPARAM,
    time: u32,
    pt: Point,
    lPrivate: u32,
}

#[repr(C)]
struct TrackMouseEventS {
    cbSize: u32,
    dwFlags: u32,
    hwndTrack: HWND,
    dwHoverTime: u32
}

#[link(name = "user32")]
extern "system" {
    fn RegisterClassExW(wc: *const WndClassExW) -> u16;
    fn CreateWindowExW(
        ex_style: u32,
        class_name: *const u16,
        window_name: *const u16,
        style: u32,
        x: i32,
        y: i32,
        width: i32,
        height: i32,
        parent: HWND,
        menu: *mut c_void,
        instance: HINSTANCE,
        param: *mut c_void,
    ) -> HWND;
    fn DefWindowProcW(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT;
    fn ShowWindow(hwnd: HWND, cmd: i32) -> i32;
    fn UpdateWindow(hwnd: HWND) -> i32;
    fn GetMessageW(msg: *mut Msg, hwnd: HWND, min: u32, max: u32) -> i32;
    fn TranslateMessage(msg: *const Msg) -> i32;
    fn DispatchMessageW(msg: *const Msg) -> LRESULT;
    fn PostQuitMessage(code: i32);
    fn DestroyWindow(hwnd: HWND) -> i32;
    fn PostMessageW(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM) -> i32;
    fn LoadIconW(instance: HINSTANCE, name: *const u16) -> HICON;
    fn LoadCursorW(instance: HINSTANCE, name: *const u16) -> HICON;
    fn GetModuleHandleW(name: *const u16) -> HINSTANCE;
    fn GetClientRect(hwnd: HWND, rect: *mut Rect) -> i32;
    fn SystemParametersInfoW(action: u32, param: u32, out: *mut c_void, win_ini: u32) -> i32;
    fn SetWindowPos(hwnd: HWND, after: HWND, x: i32, y: i32, cx: i32, cy: i32, flags: u32) -> i32;
    fn InvalidateRect(hwnd: HWND, rect: *const Rect, erase: i32) -> i32;
    fn BeginPaint(hwnd: HWND, ps: *mut PaintStruct) -> HDC;
    fn EndPaint(hwnd: HWND, ps: *const PaintStruct) -> i32;
    fn FillRect(hdc: HDC, rect: *const Rect, brush: HBRUSH) -> i32;
    fn DrawTextW(hdc: HDC, text: *const u16, len: i32, rect: *mut Rect, format: u32) -> i32;
    fn SetTimer(hwnd: HWND, id: usize, elapse: u32, func: *mut c_void) -> usize;
    fn KillTimer(hwnd: HWND, id: usize) -> i32;
    fn GetDpiForWindow(hwnd: HWND) -> u32;
    fn GetDpiForSystem() -> u32;
    fn SetProcessDpiAwarenessContext(ctx: isize) -> i32;
    fn TrackMouseEvent(tme: *mut TrackMouseEventS) -> i32;
    fn SetCursor(cursor: HICON) -> HICON;
    fn CreatePopupMenu() -> HMENU;
    fn AppendMenuW(menu: HMENU, flags: u32, id: usize, text: *const u16) -> i32;
    fn TrackPopupMenu(menu: HMENU, flags: u32, x: i32, y: i32, reserved: i32, hwnd: HWND, rect: *const c_void) -> i32;
    fn DestroyMenu(menu: HMENU) -> i32;
    fn SetForegroundWindow(hwnd: HWND) -> i32;
    fn GetCursorPos(pt: *mut Point) -> i32;
}

#[link(name = "gdi32")]
extern "system" {
    fn CreateFontW(
        height: i32,
        width: i32,
        escapement: i32,
        orientation: i32,
        weight: i32,
        italic: u32,
        underline: u32,
        strike_out: u32,
        char_set: u32,
        out_precision: u32,
        clip_precision: u32,
        quality: u32,
        pitch_and_family: u32,
        face: *const u16,
    ) -> HFONT;
    fn SelectObject(hdc: HDC, obj: HGDIOBJ) -> HGDIOBJ;
    fn DeleteObject(obj: HGDIOBJ) -> i32;
    fn SetBkMode(hdc: HDC, mode: i32) -> i32;
    fn SetTextColor(hdc: HDC, color: u32) -> u32;
    fn CreateCompatibleDC(hdc: HDC) -> HDC;
    fn CreateCompatibleBitmap(hdc: HDC, width: i32, height: i32) -> HBITMAP;
    fn BitBlt(
        dst: HDC,
        x: i32,
        y: i32,
        width: i32,
        height: i32,
        src: HDC,
        src_x: i32,
        src_y: i32,
        rop: u32,
    ) -> i32;
    fn DeleteDC(hdc: HDC) -> i32;
    fn CreateSolidBrush(color: u32) -> HBRUSH;
    fn CreatePen(style: i32, width: i32, color: u32) -> HPEN;
    fn RoundRect(hdc: HDC, left: i32, top: i32, right: i32, bottom: i32, w: i32, h: i32) -> i32;
}

#[link(name = "kernel32")]
extern "system" {
    fn FreeConsole() -> i32;
}

#[link(name = "shell32")]
extern "system" {
    fn ShellExecuteW(
        hwnd: HWND,
        operation: *const u16,
        file: *const u16,
        parameters: *const u16,
        directory: *const u16,
        show_cmd: i32,
    ) -> HINSTANCE;
}

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

fn parse_hex_color(s: &str) -> u32 {
    if s.len() == 7 && s.starts_with('#') {
        if let Ok(val) = u32::from_str_radix(&s[1..], 16) {
            let r = (val >> 16) & 0xFF;
            let g = (val >> 8) & 0xFF;
            let b = val & 0xFF;
            return rgb(r, g, b);
        }
    }
    COLOR_TEAL
}

// ---------------------------------------------------------------------------
// Pure presentation logic (unit-tested)
// ---------------------------------------------------------------------------

#[derive(Clone, Debug, PartialEq)]
pub struct Aggregated {
    pub name: String,
    pub write_bytes: u64,
    pub day_bytes: f64,
    pub rate_bps: f64,
    pub processes: u32,
    pub exe_path: Option<String>,
}

#[derive(Clone, Debug, PartialEq)]
pub struct TopRow {
    pub name: String,
    pub write_bytes: u64,
    pub day_bytes: f64,
    pub rate_bps: f64,
    pub processes: u32,
    pub life: String,
    pub exe_path: Option<String>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum SortBy {
    WrittenBytes,
    LifePerYear,
    RateMbS,
}

impl SortBy {
    pub fn from_str(s: &str) -> SortBy {
        match s {
            "life_per_year" => SortBy::LifePerYear,
            "rate_mb_s" => SortBy::RateMbS,
            _ => SortBy::WrittenBytes,
        }
    }
}

/// Groups equal process names, sums their writes and sorts according to `sort_by`.
pub fn aggregate_processes(entries: &[(String, u64, f64, f64, Option<String>)], sort_by: SortBy) -> Vec<Aggregated> {
    use std::collections::BTreeMap;
    let mut grouped: BTreeMap<String, (u64, f64, f64, u32, Option<String>)> = BTreeMap::new();
    for (name, write_bytes, day_bytes, rate_bps, exe_path) in entries {
        let slot = grouped.entry(name.clone()).or_insert((0, 0.0, 0.0, 0, None));
        slot.0 = slot.0.saturating_add(*write_bytes);
        slot.1 += *day_bytes;
        slot.2 = slot.2.max(*rate_bps);
        slot.3 += 1;
        if slot.4.is_none() {
            slot.4 = exe_path.clone();
        }
    }
    let mut rows: Vec<Aggregated> = grouped
        .into_iter()
        .map(|(name, (write_bytes, day_bytes, rate_bps, processes, exe_path))| Aggregated {
            name,
            write_bytes,
            day_bytes,
            rate_bps,
            processes,
            exe_path,
        })
        .collect();
    match sort_by {
        SortBy::WrittenBytes => {
            rows.sort_by(|a, b| b.write_bytes.cmp(&a.write_bytes).then_with(|| a.name.cmp(&b.name)));
        }
        SortBy::LifePerYear => {
            rows.sort_by(|a, b| {
                b.day_bytes
                    .partial_cmp(&a.day_bytes)
                    .unwrap_or(std::cmp::Ordering::Equal)
                    .then_with(|| a.name.cmp(&b.name))
            });
        }
        SortBy::RateMbS => {
            rows.sort_by(|a, b| {
                b.rate_bps
                    .partial_cmp(&a.rate_bps)
                    .unwrap_or(std::cmp::Ordering::Equal)
                    .then_with(|| a.name.cmp(&b.name))
            });
        }
    }
    rows
}

/// Converts a raw GUI snapshot into aggregated rows with rolling rates.
pub fn aggregate_snapshot(
    samples: &[ProcessWrite],
    now_filetime: u64,
    rolling: &RollingWindow,
    now_secs: f64,
) -> Vec<Aggregated> {
    let stats = rolling.stats(now_secs);
    let rate_map: std::collections::BTreeMap<String, f64> = stats.iter().map(|s| (s.name.clone(), s.rate_60)).collect();

    let entries: Vec<(String, u64, f64, f64, Option<String>)> = samples
        .iter()
        .map(|s| {
            let age_secs = match s.creation_filetime {
                Some(c) if now_filetime > c => (((now_filetime - c) as f64) / 10_000_000.0).max(1.0),
                _ => 86_400.0,
            };
            let day_bytes = s.write_bytes as f64 * 86_400.0 / age_secs;
            let rate = rate_map.get(&s.name).copied().unwrap_or(0.0);
            (s.name.clone(), s.write_bytes, day_bytes, rate, s.exe_path.clone())
        })
        .collect();
    aggregate_processes(&entries, SortBy::WrittenBytes)
}

/// Returns rows for display, filtered by `max_rows` and `hide_under_mb`.
pub fn rows_from_snapshot(
    samples: &[ProcessWrite],
    rated_tbw_bytes: u64,
    now_filetime: u64,
    rolling: &RollingWindow,
    now_secs: f64,
    limit: usize,
    hide_under_mb: f64,
    sort_by: SortBy,
) -> Vec<TopRow> {
    let mut aggregated = aggregate_snapshot(samples, now_filetime, rolling, now_secs);
    match sort_by {
        SortBy::WrittenBytes => {}
        SortBy::LifePerYear => {
            aggregated.sort_by(|a, b| {
                b.day_bytes
                    .partial_cmp(&a.day_bytes)
                    .unwrap_or(std::cmp::Ordering::Equal)
                    .then_with(|| a.name.cmp(&b.name))
            });
        }
        SortBy::RateMbS => {
            let stats = rolling.stats(now_secs);
            let rate_map: std::collections::BTreeMap<String, f64> = stats.iter().map(|s| (s.name.clone(), s.rate_60)).collect();
            for a in &mut aggregated {
                a.rate_bps = rate_map.get(&a.name).copied().unwrap_or(0.0);
            }
            aggregated.sort_by(|a, b| {
                b.rate_bps
                    .partial_cmp(&a.rate_bps)
                    .unwrap_or(std::cmp::Ordering::Equal)
                    .then_with(|| a.name.cmp(&b.name))
            });
        }
    }

    let min_bytes = (hide_under_mb * 1_000_000.0) as u64;
    aggregated
        .into_iter()
        .filter(|a| a.write_bytes >= min_bytes)
        .take(limit)
        .map(|a| {
            let pct = ssd_percent_per_year(a.day_bytes, rated_tbw_bytes);
            let rate_bps = a.rate_bps;
            TopRow {
                name: a.name,
                write_bytes: a.write_bytes,
                day_bytes: a.day_bytes,
                rate_bps,
                processes: a.processes,
                life: format_ssd_life(pct),
                exe_path: a.exe_path,
            }
        })
        .collect()
}

/// Estimated share of the rated endurance used per year at this pace.
pub fn ssd_percent_per_year(day_bytes: f64, rated_tbw_bytes: u64) -> Option<f64> {
    if rated_tbw_bytes == 0 || !day_bytes.is_finite() || day_bytes < 0.0 {
        return None;
    }
    Some(day_bytes * 365.0 * 100.0 / rated_tbw_bytes as f64)
}

pub fn format_ssd_life(percent_per_year: Option<f64>) -> String {
    let p = match percent_per_year {
        Some(p) if p.is_finite() && p >= 0.0 => p,
        _ => return "n/a".to_string(),
    };
    if p < 0.1 {
        "under 0.1%".to_string()
    } else if p < 1.0 {
        format!("{:.1}%", (p * 10.0).floor() / 10.0)
    } else if p < 10.0 {
        format!("{:.1}%", p)
    } else {
        format!("{:.0}%", p)
    }
}

/// Human readable write volume with one decimal ("105.2 GB", "954.1 MB").
/// `unit_mode`: "decimal" (KB/MB/GB) or "binary" (KiB/MiB/GiB).
pub fn format_written(bytes: u64, unit_mode: &str) -> String {
    if bytes == 0 {
        return "0 B".to_string();
    }
    let binary = unit_mode == "binary";
    let step = if binary { 1024.0 } else { 1000.0 };
    let units_dec = ["B", "KB", "MB", "GB", "TB"];
    let units_bin = ["B", "KiB", "MiB", "GiB", "TiB"];
    let units = if binary { &units_bin } else { &units_dec };

    let mut value = bytes as f64;
    let mut unit = 0usize;
    while value >= step && unit + 1 < units.len() {
        value /= step;
        unit += 1;
    }
    if unit + 1 < units.len() && (value * 10.0).round() >= step * 10.0 {
        value /= step;
        unit += 1;
    }
    // For bytes (unit 0), don't show decimal
    if unit == 0 {
        format!("{} {}", value.round() as u64, units[unit])
    } else {
        format!("{:.1} {}", value, units[unit])
    }
}

/// Human readable rate: MB/s or MiB/s with one decimal.
pub fn format_rate(bps: f64, unit_mode: &str) -> String {
    let binary = unit_mode == "binary";
    let step = if binary { 1024.0 * 1024.0 } else { 1_000_000.0 };
    if bps < step {
        return format!("{:.1} KB/s", bps / 1000.0);
    }
    let units = if binary { "MiB/s" } else { "MB/s" };
    format!("{:.1} {}", bps / step, units)
}

/// Shortens a name to at most `max_chars` characters using a trailing "...".
pub fn truncate_name(name: &str, max_chars: usize) -> String {
    let count = name.chars().count();
    if count <= max_chars {
        return name.to_string();
    }
    if max_chars == 0 {
        return String::new();
    }
    if max_chars <= 3 {
        return name.chars().take(max_chars).collect();
    }
    let mut out: String = name.chars().take(max_chars - 3).collect();
    out.push_str("...");
    out
}

fn now_filetime() -> u64 {
    let unix = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos())
        .unwrap_or(0);
    (unix / 100) as u64 + 116_444_736_000_000_000
}

// ---------------------------------------------------------------------------
// Win32 UI state & painting
// ---------------------------------------------------------------------------

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum UiButton {
    Refresh,
    Close,
    AdminRelaunch,
}

struct Colors {
    bg: u32,
    title: u32,
    text: u32,
    muted: u32,
    footer: u32,
    separator: u32,
    track: u32,
    teal: u32,
}

impl Colors {
    fn light() -> Colors {
        Colors {
            bg: COLOR_BG_LIGHT,
            title: COLOR_TITLE_LIGHT,
            text: COLOR_TEXT_LIGHT,
            muted: COLOR_MUTED_LIGHT,
            footer: COLOR_FOOTER_LIGHT,
            separator: COLOR_SEPARATOR_LIGHT,
            track: COLOR_TRACK_LIGHT,
            teal: COLOR_TEAL,
        }
    }
    fn dark() -> Colors {
        Colors {
            bg: COLOR_BG_DARK,
            title: COLOR_TITLE_DARK,
            text: COLOR_TEXT_DARK,
            muted: COLOR_MUTED_DARK,
            footer: COLOR_FOOTER_DARK,
            separator: COLOR_SEPARATOR_DARK,
            track: COLOR_TRACK_DARK,
            teal: COLOR_TEAL,
        }
    }
    fn from_theme(theme: &str) -> Colors {
        if theme == "dark" { Colors::dark() } else { Colors::light() }
    }
}

struct Fonts {
    title: HFONT,
    subtitle: HFONT,
    column: HFONT,
    row: HFONT,
    footer: HFONT,
    button: HFONT,
}

impl Fonts {
    fn create(dpi: u32) -> Fonts {
        let s = dpi as f64 / 96.0;
        let px = |v: f64| -((v * s).round().max(1.0) as i32);
        let face = wide("Segoe UI");
        let make = |size: f64, weight: i32| unsafe {
            CreateFontW(
                px(size),
                0,
                0,
                0,
                weight,
                0,
                0,
                0,
                1, // DEFAULT_CHARSET
                0,
                0,
                CLEARTYPE_QUALITY,
                0,
                face.as_ptr(),
            )
        };
        Fonts {
            title: make(23.0, 700),
            subtitle: make(13.0, 400),
            column: make(11.0, 600),
            row: make(14.0, 400),
            footer: make(12.0, 400),
            button: make(13.0, 600),
        }
    }

    fn destroy(&mut self) {
        unsafe {
            for f in [
                self.title,
                self.subtitle,
                self.column,
                self.row,
                self.footer,
                self.button,
            ] {
                if !f.is_null() {
                    DeleteObject(f);
                }
            }
        }
        self.title = ptr::null_mut();
        self.subtitle = ptr::null_mut();
        self.column = ptr::null_mut();
        self.row = ptr::null_mut();
        self.footer = ptr::null_mut();
        self.button = ptr::null_mut();
    }
}

struct GuiState {
    hwnd: HWND,
    dpi: u32,
    fonts: Fonts,
    rows: Vec<TopRow>,
    max_bytes: u64,
    rated_tbw_bytes: u64,
    hover: Option<UiButton>,
    pressed: Option<UiButton>,
    tracking: bool,
    refresh_rect: Rect,
    close_rect: Rect,
    admin_rect: Rect,
    right_click_row: Option<usize>,
    sort_by: SortBy,
    sort_column: Option<usize>,
    sort_ascending: bool,
    colors: Colors,
    ui_cfg: UiConfig,
    rolling: RollingWindow,
    history_window: history::HistoryWindow,
    volumes: Vec<(String, f64)>,
    exe_path: String,
}

impl GuiState {
    fn refresh_data(&mut self) {
        let cfg_path = temp_path::config_path();
        let cfg = match Config::load_or_create(&cfg_path) {
            Ok((cfg, _)) => cfg,
            Err(_) => Config::default(),
        };
        self.ui_cfg = cfg.ui.clone();
        self.rated_tbw_bytes = cfg.rated_tbw_bytes.max(1);
        self.colors = Colors::from_theme(&self.ui_cfg.theme);
        self.rolling = RollingWindow::new();

        let (samples, _inaccessible) = collector::process_write_snapshot();
        let now_ft = now_filetime();
        let now_secs = util::now_unix();
        self.rows = rows_from_snapshot(
            &samples,
            self.rated_tbw_bytes,
            now_ft,
            &self.rolling,
            now_secs,
            self.ui_cfg.max_rows,
            self.ui_cfg.hide_under_mb,
            self.sort_by,
        );
        self.max_bytes = self.rows.first().map(|r| r.write_bytes).unwrap_or(0);

        let today = util::date_utc(util::now_unix_secs());
        let dir = history::history_dir();
        self.history_window = history::aggregate_window(&dir, &today, 7);

        self.volumes = collector::collect_volumes()
            .into_iter()
            .filter(|v| v.used_percent >= self.ui_cfg.volume_warn_percent)
            .map(|v| (v.mount, v.used_percent))
            .collect();
    }

    fn set_dpi(&mut self, dpi: u32) {
        if dpi == 0 || dpi == self.dpi {
            return;
        }
        self.dpi = dpi;
        self.fonts.destroy();
        self.fonts = Fonts::create(dpi);
    }

    fn hit_button(&self, x: i32, y: i32) -> Option<UiButton> {
        let inside = |r: &Rect| x >= r.left && x < r.right && y >= r.top && y < r.bottom;
        if inside(&self.close_rect) {
            Some(UiButton::Close)
        } else if inside(&self.refresh_rect) {
            Some(UiButton::Refresh)
        } else if inside(&self.admin_rect) {
            Some(UiButton::AdminRelaunch)
        } else {
            None
        }
    }

    fn hit_row(&self, x: i32, y: i32, rows_top: i32, row_h: i32, m: i32, right: i32) -> Option<usize> {
        if y < rows_top || x < m || x >= right {
            return None;
        }
        let idx = ((y - rows_top) / row_h) as usize;
        if idx < self.rows.len() {
            Some(idx)
        } else {
            None
        }
    }

    fn hit_sort_column(&self, x: i32, y: i32, col_y: i32, col_h: i32, m: i32, right: i32, bar_x: i32, bar_w: i32, written_right: i32, name_w: i32) -> Option<usize> {
        if y < col_y || y >= col_y + col_h {
            return None;
        }
        if x >= m && x < m + name_w {
            Some(0)
        } else if x >= bar_x && x < bar_x + bar_w {
            Some(1)
        } else if x >= written_right - 200 && x < written_right {
            Some(2)
        } else if x >= right - 180 && x < right {
            Some(3)
        } else {
            None
        }
    }
}

thread_local! {
    static STATE: RefCell<Option<GuiState>> = const { RefCell::new(None) };
}

fn scaled(v: f64, s: f64) -> i32 {
    (v * s).round() as i32
}

unsafe fn fill_rect(hdc: HDC, rect: Rect, color: u32) {
    let brush = CreateSolidBrush(color);
    FillRect(hdc, &rect, brush);
    DeleteObject(brush);
}

unsafe fn fill_round_rect(hdc: HDC, rect: Rect, radius: i32, fill: u32, border: Option<u32>) {
    let brush = CreateSolidBrush(fill);
    let pen = CreatePen(0, 1, border.unwrap_or(fill));
    let old_brush = SelectObject(hdc, brush);
    let old_pen = SelectObject(hdc, pen);
    let d = radius * 2;
    RoundRect(hdc, rect.left, rect.top, rect.right, rect.bottom, d, d);
    SelectObject(hdc, old_brush);
    SelectObject(hdc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);
}

unsafe fn draw_text(hdc: HDC, text: &str, mut rect: Rect, font: HFONT, color: u32, flags: u32) -> i32 {
    if text.is_empty() || rect.right <= rect.left {
        return 0;
    }
    let old = SelectObject(hdc, font);
    SetTextColor(hdc, color);
    SetBkMode(hdc, 1);
    let w = wide(text);
    let result = DrawTextW(hdc, w.as_ptr(), -1, &mut rect, flags);
    SelectObject(hdc, old);
    result
}

unsafe fn measure_text_height(hdc: HDC, text: &str, width: i32, font: HFONT) -> i32 {
    let old = SelectObject(hdc, font);
    SetBkMode(hdc, 1);
    let w = wide(text);
    let mut rect = Rect {
        left: 0,
        top: 0,
        right: width.max(1),
        bottom: 0,
    };
    DrawTextW(
        hdc,
        w.as_ptr(),
        -1,
        &mut rect,
        DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX,
    );
    SelectObject(hdc, old);
    (rect.bottom - rect.top).max(1)
}

const FOOTER_TEXT_DE: &str = "SSD life/year is an estimate: how much of a typical 1 TB drive's rated life this pace would use in a year. Smaller drives wear faster. Writing a lot is not a fault by itself, and what programs write to files is not exactly what the SSD writes.";
const FOOTER_TEXT_EN: &str = "SSD life/year is an estimate: how much of a typical 1 TB drive's rated life this pace would use in a year. Smaller drives wear faster. Writing a lot is not a fault by itself, and what programs write to files is not exactly what the SSD writes.";

unsafe fn draw_button(
    hdc: HDC,
    rect: Rect,
    label: &str,
    primary: bool,
    hovered: bool,
    pressed: bool,
    font: HFONT,
    s: f64,
    colors: &Colors,
) {
    let (fill, border, text_color) = if primary {
        let fill = if pressed {
            COLOR_PRIMARY_PRESSED
        } else if hovered {
            COLOR_PRIMARY_HOVER
        } else {
            COLOR_PRIMARY
        };
        (fill, fill, COLOR_WHITE)
    } else {
        let fill = if pressed {
            COLOR_BTN_PRESSED
        } else if hovered {
            COLOR_BTN_HOVER
        } else {
            COLOR_WHITE
        };
        (fill, COLOR_BTN_BORDER, colors.text)
    };
    fill_round_rect(hdc, rect, scaled(8.0, s), fill, Some(border));
    draw_text(
        hdc,
        label,
        rect,
        font,
        text_color,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
    );
}

unsafe fn draw_content(hdc: HDC, w: i32, h: i32, state: &mut GuiState) {
    let s = state.dpi as f64 / 96.0;
    let m = scaled(28.0, s);
    let right = w - m;
    let inner_w = (right - m).max(1);

    let de = state.ui_cfg.language == "de";

    let title_y = m - scaled(4.0, s);
    let title_h = scaled(36.0, s);
    let title_rect = Rect { left: m, top: title_y, right, bottom: title_y + title_h };
    let title_text = if de { "Meist geschrieben in den letzten 7 Tagen" } else { "Most written in the last 7 days" };
    draw_text(hdc, title_text, title_rect, state.fonts.title, state.colors.title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    let sub_y = title_y + title_h;
    let sub_h = scaled(20.0, s);
    let sub_text = if state.history_window.is_ready() {
        if de { "Basierend auf 7-Tage-Historie" } else { "Based on 7-day history" }
    } else {
        if de { "Aktueller Snapshot / Prozess-I/O seit Start - noch keine 7-Tage-Historie" } else { "Current snapshot / process I/O since start - no 7-day history recorded yet" }
    };
    draw_text(hdc, sub_text, Rect { left: m, top: sub_y, right, bottom: sub_y + sub_h }, state.fonts.subtitle, state.colors.muted, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    let name_w = ((inner_w as f64) * 0.28) as i32;
    let bar_x = m + ((inner_w as f64) * 0.30) as i32;
    let bar_w = ((inner_w as f64) * 0.34) as i32;
    let written_right = m + ((inner_w as f64) * 0.80) as i32;

    let col_y = sub_y + sub_h + scaled(14.0, s);
    let col_h = scaled(18.0, s);
    let col_rect = |left: i32, right_edge: i32, align_right: bool| -> Rect {
        if align_right {
            Rect { left: (right_edge - scaled(220.0, s)).max(left), top: col_y, right: right_edge, bottom: col_y + col_h }
        } else {
            Rect { left, top: col_y, right: right_edge, bottom: col_y + col_h }
        }
    };
    let col_flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    let (name_hdr, written_hdr, life_hdr, rate_hdr) = if de { ("Prozess", "Geschrieben", "SSD-Leben/Jahr", "Schreibrate") } else { ("Process", "Written", "SSD life/year", "Write rate") };
    draw_text(hdc, name_hdr, col_rect(m, m + name_w, false), state.fonts.column, state.colors.muted, DT_LEFT | col_flags);
    if bar_w > scaled(40.0, s) {
        draw_text(hdc, rate_hdr, col_rect(bar_x, bar_x + bar_w, false), state.fonts.column, state.colors.muted, DT_LEFT | col_flags);
    }
    draw_text(hdc, written_hdr, col_rect(0, written_right, true), state.fonts.column, state.colors.muted, DT_RIGHT | col_flags);
    draw_text(hdc, life_hdr, col_rect(0, right, true), state.fonts.column, state.colors.muted, DT_RIGHT | col_flags);

    let sep_y = col_y + col_h + scaled(6.0, s);
    fill_rect(hdc, Rect { left: m, top: sep_y, right, bottom: sep_y + 1 }, state.colors.separator);

    let mut vol_y = sep_y + scaled(8.0, s);
    if !state.volumes.is_empty() {
        let vol_h = scaled(22.0, s);
        let bar = Rect { left: m, top: vol_y, right, bottom: vol_y + vol_h };
        let warn_color = rgb(0xF5, 0x9E, 0x0B);
        fill_rect(hdc, bar, warn_color);
        let text = if de { "Laufwerke fast voll:" } else { "Volumes nearly full:" };
        let details = state.volumes.iter().map(|(m, p)| format!("{} {:.1}%", m, p)).collect::<Vec<_>>().join("  ");
        draw_text(hdc, &format!("{} {}", text, details), bar, state.fonts.subtitle, COLOR_WHITE, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        vol_y += vol_h + scaled(8.0, s);
    }

    let btn_h = scaled(34.0, s);
    let btn_w = scaled(104.0, s);
    let btn_gap = scaled(10.0, s);
    let btn_y = h - m - btn_h;
    let close_rect = Rect { left: right - btn_w, top: btn_y, right, bottom: btn_y + btn_h };
    let admin_rect = Rect { left: close_rect.left - btn_gap - btn_w, top: btn_y, right: close_rect.left - btn_gap, bottom: btn_y + btn_h };
    let refresh_rect = Rect { left: admin_rect.left - btn_gap - btn_w, top: btn_y, right: admin_rect.left - btn_gap, bottom: btn_y + btn_h };
    state.close_rect = close_rect;
    state.admin_rect = admin_rect;
    state.refresh_rect = refresh_rect;

    let footer_text = if de { FOOTER_TEXT_DE } else { FOOTER_TEXT_EN };
    let footer_h = measure_text_height(hdc, footer_text, inner_w, state.fonts.footer);
    let footer_bottom = btn_y - scaled(12.0, s);
    let footer_top = footer_bottom - footer_h;
    draw_text(hdc, footer_text, Rect { left: m, top: footer_top, right, bottom: footer_bottom }, state.fonts.footer, state.colors.footer, DT_LEFT | DT_WORDBREAK | DT_TOP | DT_NOPREFIX);

    let rows_top = vol_y;
    let rows_bottom = footer_top - scaled(12.0, s);
    let row_h = scaled(30.0, s);
    let visible = if row_h > 0 && rows_bottom > rows_top { ((rows_bottom - rows_top) / row_h) as usize } else { 0 };

    if state.rows.is_empty() {
        let empty_text = if de { "Keine Schreibdaten von Prozessen verfügbar." } else { "No process write data available." };
        draw_text(hdc, empty_text, Rect { left: m, top: rows_top, right, bottom: rows_top + row_h * 2 }, state.fonts.row, state.colors.muted, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    } else if visible == 0 {
        return;
    }

    let row_font_px = 14.0 * s;
    let max_chars = ((name_w as f64) / (row_font_px * 0.58)).floor().max(4.0) as usize;
    let bar_h = scaled(10.0, s).max(4);
    let row_flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;

    for (i, row) in state.rows.iter().take(visible).enumerate() {
        let top = rows_top + (i as i32) * row_h;
        let center = top + row_h / 2;
        let name = truncate_name(&row.name, max_chars);
        draw_text(hdc, &name, Rect { left: m, top, right: m + name_w, bottom: top + row_h }, state.fonts.row, state.colors.text, DT_LEFT | row_flags);

        let track = Rect { left: bar_x, top: center - bar_h / 2, right: bar_x + bar_w, bottom: center - bar_h / 2 + bar_h };
        fill_round_rect(hdc, track, bar_h / 2, state.colors.track, None);
        if state.max_bytes > 0 && row.write_bytes > 0 && bar_w > 0 {
            let ratio = row.write_bytes as f64 / state.max_bytes as f64;
            let fill_w = ((bar_w as f64) * ratio).round() as i32;
            let fill_w = fill_w.clamp(bar_h, bar_w);
            let fill = Rect { left: bar_x, top: track.top, right: bar_x + fill_w, bottom: track.bottom };
            let bar_color = parse_hex_color(&state.ui_cfg.bar_color);
            fill_round_rect(hdc, fill, bar_h / 2, bar_color, None);
        }

        let written = format_written(row.write_bytes, &state.ui_cfg.unit_mode);
        draw_text(hdc, &written, Rect { left: (written_right - scaled(200.0, s)).max(m), top, right: written_right, bottom: top + row_h }, state.fonts.row, state.colors.text, DT_RIGHT | row_flags);

        draw_text(hdc, &row.life, Rect { left: (right - scaled(180.0, s)).max(m), top, right, bottom: top + row_h }, state.fonts.row, state.colors.text, DT_RIGHT | row_flags);
    }

    let (admin_label, refresh_label, close_label) = if de { ("Als Admin neu starten", "Aktualisieren", "Schließen") } else { ("Restart as Admin", "Refresh", "Close") };
    draw_button(hdc, refresh_rect, refresh_label, false, state.hover == Some(UiButton::Refresh), state.pressed == Some(UiButton::Refresh), state.fonts.button, s, &state.colors);
    draw_button(hdc, admin_rect, admin_label, true, state.hover == Some(UiButton::AdminRelaunch), state.pressed == Some(UiButton::AdminRelaunch), state.fonts.button, s, &state.colors);
    draw_button(hdc, close_rect, close_label, true, state.hover == Some(UiButton::Close), state.pressed == Some(UiButton::Close), state.fonts.button, s, &state.colors);
}

unsafe fn paint(hwnd: HWND) {
    let mut ps = PaintStruct::default();
    let hdc = BeginPaint(hwnd, &mut ps);
    let mut rc = Rect::default();
    GetClientRect(hwnd, &mut rc);
    let w = rc.right.max(1);
    let h = rc.bottom.max(1);
    let mem = CreateCompatibleDC(hdc);
    let bmp = CreateCompatibleBitmap(hdc, w, h);
    let old_bmp = SelectObject(mem, bmp);

    fill_rect(mem, Rect { left: 0, top: 0, right: w, bottom: h }, STATE.with(|cell| cell.borrow().as_ref().map(|st| st.colors.bg).unwrap_or(COLOR_BG_LIGHT)));

    STATE.with(|cell| {
        if let Some(state) = cell.borrow_mut().as_mut() {
            draw_content(mem, w, h, state);
        }
    });

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old_bmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

unsafe fn invalidate(hwnd: HWND) {
    InvalidateRect(hwnd, ptr::null(), 0);
}

fn mouse_xy(lparam: LPARAM) -> (i32, i32) {
    let x = (lparam & 0xFFFF) as i16 as i32;
    let y = ((lparam >> 16) & 0xFFFF) as i16 as i32;
    (x, y)
}

fn show_row_context_menu(hwnd: HWND, row_idx: usize) {
    STATE.with(|cell| {
        if let Some(state) = cell.borrow().as_ref() {
            if row_idx >= state.rows.len() {
                return;
            }
            let de = state.ui_cfg.language == "de";
            let menu = unsafe { CreatePopupMenu() };
            if menu.is_null() {
                return;
            }
            let (open_label, ignore_label, copy_label) = if de {
                ("Dateipfad im Explorer öffnen", "In Ignore-Liste eintragen", "Zeile kopieren")
            } else {
                ("Open file location in Explorer", "Add to ignore list", "Copy row")
            };
            let items = [(open_label, CMD_OPEN_EXPLORER), (ignore_label, CMD_IGNORE_PROCESS), (copy_label, CMD_COPY_ROW)];
            unsafe {
                for (label, id) in items {
                    let text = wide(label);
                    AppendMenuW(menu, 0, id, text.as_ptr());
                }
                let mut pt = Point { x: 0, y: 0 };
                GetCursorPos(&mut pt);
                SetForegroundWindow(hwnd);
                let cmd = TrackPopupMenu(menu, 0x0100 | 0x0002, pt.x, pt.y, 0, hwnd, ptr::null());
                PostMessageW(hwnd, 0, 0, 0);
                DestroyMenu(menu);
                if cmd > 0 {
                    PostMessageW(hwnd, WM_COMMAND, cmd as WPARAM, row_idx as LPARAM);
                }
            }
        }
    });
}

fn handle_context_command(hwnd: HWND, cmd: usize, row_idx: usize) {
    STATE.with(|cell| {
        if let Some(state) = cell.borrow_mut().as_mut() {
            if row_idx >= state.rows.len() {
                return;
            }
            let row = &state.rows[row_idx];
            match cmd {
                CMD_OPEN_EXPLORER => {
                    if let Some(exe) = &row.exe_path {
                        if let Some(parent) = Path::new(exe).parent() {
                            let path_w = wide(&parent.to_string_lossy());
                            unsafe { ShellExecuteW(hwnd, ptr::null(), path_w.as_ptr(), ptr::null(), ptr::null(), 1); }
                        }
                    }
                }
                CMD_IGNORE_PROCESS => {
                    let cfg_path = temp_path::config_path();
                    if let Ok((mut cfg, _)) = Config::load_or_create(&cfg_path) {
                        if !cfg.ui.ignore_processes.iter().any(|n| n.eq_ignore_ascii_case(&row.name)) {
                            cfg.ui.ignore_processes.push(row.name.clone());
                            if let Ok(()) = write_config(&cfg_path, &cfg) {
                                state.ui_cfg = cfg.ui.clone();
                                state.refresh_data();
                                unsafe { invalidate(hwnd); }
                            }
                        }
                    }
                }
                CMD_COPY_ROW => {
                    state.refresh_data();
                    unsafe { invalidate(hwnd); }
                }
                CMD_ADMIN_RELAUNCH => {
                    let exe = &state.exe_path;
                    let args = std::env::args().skip(1).collect::<Vec<_>>().join(" ");
                    unsafe { ShellExecuteW(hwnd, wide("runas").as_ptr(), wide(exe).as_ptr(), wide(&args).as_ptr(), ptr::null(), 1); }
                }
                _ => {}
            }
        }
    });
}

unsafe extern "system" fn wnd_proc(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    match msg {
        WM_CREATE => {
            let dpi = { let d = GetDpiForWindow(hwnd); if d == 0 { 96 } else { d } };
            let exe_path = std::env::current_exe().map(|p| p.to_string_lossy().to_string()).unwrap_or_default();
            let mut state = GuiState {
                hwnd, dpi, fonts: Fonts::create(dpi), rows: Vec::new(), max_bytes: 0,
                rated_tbw_bytes: 600_000_000_000_000, hover: None, pressed: None, tracking: false,
                refresh_rect: Rect::default(), close_rect: Rect::default(), admin_rect: Rect::default(),
                right_click_row: None, sort_by: SortBy::WrittenBytes, sort_column: None, sort_ascending: false,
                colors: Colors::light(), ui_cfg: UiConfig::default(), rolling: RollingWindow::new(),
                history_window: history::HistoryWindow { totals: BTreeMap::new(), days_with_data: 0, has_previous_day: false },
                volumes: Vec::new(), exe_path,
            };
            state.refresh_data();
            STATE.with(|cell| *cell.borrow_mut() = Some(state));
            let interval = STATE.with(|cell| cell.borrow().as_ref().map(|s| s.ui_cfg.refresh_interval_secs.max(1) * 1000).unwrap_or(5000));
            SetTimer(hwnd, TIMER_ID, interval as u32, ptr::null_mut());
            0
        }
        WM_TIMER => {
            if wparam == TIMER_ID {
                STATE.with(|cell| {
                    if let Some(state) = cell.borrow_mut().as_mut() {
                        let (samples, _) = collector::process_write_snapshot();
                        let now_ft = now_filetime();
                        let now_secs = util::now_unix();
                        for s in &samples {
                            state.rolling.observe(now_secs, &[(s.name.clone(), s.write_bytes)]);
                        }
                        state.rows = rows_from_snapshot(&samples, state.rated_tbw_bytes, now_ft, &state.rolling, now_secs, state.ui_cfg.max_rows, state.ui_cfg.hide_under_mb, state.sort_by);
                        state.max_bytes = state.rows.first().map(|r| r.write_bytes).unwrap_or(0);
                        state.volumes = collector::collect_volumes().into_iter().filter(|v| v.used_percent >= state.ui_cfg.volume_warn_percent).map(|v| (v.mount, v.used_percent)).collect();
                    }
                });
                invalidate(hwnd);
            }
            0
        }
        WM_ERASEBKGND => 1,
        WM_PAINT => { paint(hwnd); 0 }
        WM_SIZE => { invalidate(hwnd); 0 }
        WM_GETMINMAXINFO => {
            let s = STATE.with(|cell| cell.borrow().as_ref().map(|st| st.dpi as f64 / 96.0).unwrap_or(1.0));
            let info = lparam as *mut MinMaxInfo;
            if !info.is_null() {
                (*info).ptMinTrackSize = Point { x: scaled(680.0, s), y: scaled(480.0, s) };
            }
            0
        }
        WM_MOUSEMOVE => {
            let (x, y) = mouse_xy(lparam);
            let mut need_invalidate = false;
            STATE.with(|cell| {
                if let Some(state) = cell.borrow_mut().as_mut() {
                    let hit = state.hit_button(x, y);
                    if hit != state.hover { state.hover = hit; need_invalidate = true; }
                    if !state.tracking {
                        let mut tme = TrackMouseEventS { cbSize: std::mem::size_of::<TrackMouseEventS>() as u32, dwFlags: TME_LEAVE, hwndTrack: hwnd, dwHoverTime: 0 };
                        TrackMouseEvent(&mut tme);
                        state.tracking = true;
                    }
                }
            });
            if need_invalidate { invalidate(hwnd); }
            0
        }
        WM_MOUSELEAVE => {
            STATE.with(|cell| { if let Some(state) = cell.borrow_mut().as_mut() { state.tracking = false; state.hover = None; state.pressed = None; } });
            invalidate(hwnd);
            0
        }
        WM_LBUTTONDOWN => {
            let (x, y) = mouse_xy(lparam);
            STATE.with(|cell| { if let Some(state) = cell.borrow_mut().as_mut() { state.pressed = state.hit_button(x, y); } });
            0
        }
        WM_LBUTTONUP => {
            let (x, y) = mouse_xy(lparam);
            let clicked = STATE.with(|cell| {
                let mut guard = cell.borrow_mut();
                match guard.as_mut() {
                    Some(state) => {
                        let hit = state.hit_button(x, y);
                        let clicked = if state.pressed.is_some() && state.pressed == hit { hit } else { None };
                        state.pressed = None;
                        clicked
                    }
                    None => None,
                }
            });
            match clicked {
                Some(UiButton::Close) => { PostMessageW(hwnd, WM_CLOSE, 0, 0); }
                Some(UiButton::Refresh) => { STATE.with(|cell| { if let Some(state) = cell.borrow_mut().as_mut() { state.refresh_data(); } }); invalidate(hwnd); }
                Some(UiButton::AdminRelaunch) => { STATE.with(|cell| { if let Some(state) = cell.borrow().as_ref() { let exe = &state.exe_path; let args = std::env::args().skip(1).collect::<Vec<_>>().join(" "); unsafe { ShellExecuteW(hwnd, wide("runas").as_ptr(), wide(exe).as_ptr(), wide(&args).as_ptr(), ptr::null(), 1); } } }); }
                None => {}
            }
            0
        }
        WM_RBUTTONUP | WM_CONTEXTMENU => {
            let (x, y) = mouse_xy(lparam);
            STATE.with(|cell| {
                if let Some(state) = cell.borrow().as_ref() {
                    let s = state.dpi as f64 / 96.0;
                    let m = scaled(28.0, s);
                    let right = 2000; // fixed reasonable width for hit testing
                    let row_h = scaled(30.0, s);
                    let rows_top = scaled(28.0, s) * 4;
                    if let Some(row_idx) = state.hit_row(x, y, rows_top, row_h, m, right) {
                        show_row_context_menu(hwnd, row_idx);
                    }
                }
            });
            0
        }
        WM_COMMAND => {
            let cmd = (wparam & 0xFFFF) as usize;
            if cmd >= CMD_OPEN_EXPLORER && cmd <= CMD_ADMIN_RELAUNCH {
                let row_idx = lparam as usize;
                handle_context_command(hwnd, cmd, row_idx);
            }
            0
        }
        WM_SETCURSOR => {
            if (lparam & 0xFFFF) as u32 == 1 {
                let hovering = STATE.with(|cell| cell.borrow().as_ref().map(|st| st.hover.is_some()).unwrap_or(false));
                let id = if hovering { IDC_HAND } else { IDC_ARROW };
                let cursor = LoadCursorW(ptr::null_mut(), id as usize as *const u16);
                SetCursor(cursor);
                return 1;
            }
            DefWindowProcW(hwnd, msg, wparam, lparam)
        }
        WM_KEYDOWN => {
            if wparam == VK_ESCAPE { PostMessageW(hwnd, WM_CLOSE, 0, 0); }
            else if wparam == VK_F5 { STATE.with(|cell| { if let Some(state) = cell.borrow_mut().as_mut() { state.refresh_data(); } }); invalidate(hwnd); }
            0
        }
        WM_DPICHANGED => {
            let new_dpi = (wparam & 0xFFFF) as u32;
            STATE.with(|cell| { if let Some(state) = cell.borrow_mut().as_mut() { state.set_dpi(new_dpi); } });
            let suggested = lparam as *const Rect;
            if !suggested.is_null() {
                let r = *suggested;
                SetWindowPos(hwnd, ptr::null_mut(), r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
            }
            invalidate(hwnd);
            0
        }
        WM_CLOSE => { DestroyWindow(hwnd); 0 }
        WM_DESTROY => {
            KillTimer(hwnd, TIMER_ID);
            STATE.with(|cell| { if let Some(mut state) = cell.borrow_mut().take() { state.fonts.destroy(); } });
            PostQuitMessage(0);
            0
        }
        _ => DefWindowProcW(hwnd, msg, wparam, lparam),
    }
}

pub fn run_gui() -> Result<(), String> {
    unsafe { FreeConsole(); let _ = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); }
    let _ = temp_path::ensure_temp_root();

    unsafe {
        let hinstance = GetModuleHandleW(ptr::null());
        let class_name = wide("SilentWriteCheckerTopWriters");
        let window_title = wide("Top writers");
        let icon = LoadIconW(hinstance, IDI_APP_ICON as usize as *const u16);
        let cursor = LoadCursorW(ptr::null_mut(), IDC_ARROW as usize as *const u16);

        let wc = WndClassExW { cbSize: std::mem::size_of::<WndClassExW>() as u32, style: 0, lpfnWndProc: Some(wnd_proc), cbClsExtra: 0, cbWndExtra: 0, hInstance: hinstance, hIcon: icon, hCursor: cursor, hbrBackground: ptr::null_mut(), lpszMenuName: ptr::null(), lpszClassName: class_name.as_ptr(), hIconSm: icon };
        if RegisterClassExW(&wc) == 0 { return Err("RegisterClassExW failed".to_string()); }

        let dpi = { let d = GetDpiForSystem(); if d == 0 { 96 } else { d } };
        let s = dpi as f64 / 96.0;
        let width = scaled(920.0, s);
        let height = scaled(700.0, s);

        let mut work = Rect { left: 0, top: 0, right: 1280, bottom: 800 };
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &mut work as *mut Rect as *mut c_void, 0);
        let x = work.left + ((work.right - work.left - width) / 2).max(0);
        let y = work.top + ((work.bottom - work.top - height) / 2).max(0);

        let hwnd = CreateWindowExW(0, class_name.as_ptr(), window_title.as_ptr(), WS_OVERLAPPEDWINDOW, x, y, width, height, ptr::null_mut(), ptr::null_mut(), hinstance, ptr::null_mut());
        if hwnd.is_null() { return Err("CreateWindowExW failed".to_string()); }

        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);

        let mut msg: Msg = std::mem::zeroed();
        loop {
            let ret = GetMessageW(&mut msg, ptr::null_mut(), 0, 0);
            if ret <= 0 { break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn format_written_uses_one_decimal_and_decimal_units() {
        assert_eq!(format_written(0, "decimal"), "0 B");
        assert_eq!(format_written(999, "decimal"), "999 B");
        assert_eq!(format_written(1_000, "decimal"), "1.0 KB");
        assert_eq!(format_written(954_100_000, "decimal"), "954.1 MB");
        assert_eq!(format_written(105_200_000_000, "decimal"), "105.2 GB");
        assert_eq!(format_written(2_500_000_000_000, "decimal"), "2.5 TB");
        assert_eq!(format_written(999_960_000, "decimal"), "1.0 GB");
    }

    #[test]
    fn format_written_binary_mode() {
        assert_eq!(format_written(1024, "binary"), "1.0 KiB");
        assert_eq!(format_written(1_048_576, "binary"), "1.0 MiB");
        assert_eq!(format_written(1_073_741_824, "binary"), "1.0 GiB");
    }

    #[test]
    fn format_rate_binary_and_decimal() {
        assert_eq!(format_rate(1_000_000.0, "decimal"), "1.0 MB/s");
        assert_eq!(format_rate(1_048_576.0, "binary"), "1.0 MiB/s");
    }

    #[test]
    fn ssd_life_formatting_matches_spec() {
        assert_eq!(format_ssd_life(Some(0.05)), "under 0.1%");
        assert_eq!(format_ssd_life(Some(0.0999)), "under 0.1%");
        assert_eq!(format_ssd_life(Some(0.1)), "0.1%");
        assert_eq!(format_ssd_life(Some(0.9)), "0.9%");
        assert_eq!(format_ssd_life(Some(0.9375)), "0.9%");
        assert_eq!(format_ssd_life(Some(6.48)), "6.5%");
        assert_eq!(format_ssd_life(Some(42.0)), "42%");
        assert_eq!(format_ssd_life(None), "n/a");
        assert_eq!(format_ssd_life(Some(f64::NAN)), "n/a");
    }

    #[test]
    fn long_names_are_truncated_with_ellipsis() {
        assert_eq!(truncate_name("brave.exe", 12), "brave.exe");
        assert_eq!(truncate_name("abcdefghijkl", 12), "abcdefghijkl");
        assert_eq!(truncate_name("abcdefghijklm", 12), "abcdefghi...");
        assert_eq!(truncate_name("abcdefghijklm", 12).chars().count(), 12);
        assert_eq!(truncate_name("abcdef", 3), "abc");
        assert_eq!(truncate_name("abcdef", 0), "");
        assert_eq!(truncate_name("äöüßäöüßäöüß", 7), "äöüß...");
        assert_eq!(truncate_name("äöüßäöüßäöüß", 7).chars().count(), 7);
    }

    #[test]
    fn aggregate_processes_sums_same_names_and_sorts_descending() {
        let entries = vec![
            ("brave.exe".to_string(), 600, 60.0, 100.0, None),
            ("code.exe".to_string(), 500, 50.0, 80.0, None),
            ("brave.exe".to_string(), 900, 90.0, 120.0, None),
            ("tiny.exe".to_string(), 600, 600.0, 50.0, None),
        ];
        let agg = aggregate_processes(&entries, SortBy::WrittenBytes);
        assert_eq!(agg.len(), 3);
        assert_eq!(agg[0].name, "brave.exe");
        assert_eq!(agg[0].write_bytes, 1500);
        assert_eq!(agg[0].processes, 2);
        assert!((agg[0].day_bytes - 150.0).abs() < 1e-9);
        assert_eq!(agg[1].name, "tiny.exe");
        assert_eq!(agg[1].write_bytes, 600);
        assert_eq!(agg[2].name, "code.exe");
        assert_eq!(agg[2].processes, 1);
    }

    #[test]
    fn aggregate_processes_sorts_by_life_per_year() {
        let entries = vec![
            ("a.exe".to_string(), 100, 10.0, 100.0, None),
            ("b.exe".to_string(), 200, 100.0, 50.0, None),
        ];
        let agg = aggregate_processes(&entries, SortBy::LifePerYear);
        assert_eq!(agg[0].name, "b.exe");
        assert_eq!(agg[1].name, "a.exe");
    }

    #[test]
    fn snapshot_rows_use_process_age_and_configured_rated_tbw() {
        let now = 200_000_000_000_000_000u64;
        let created_1000s_ago = now - 1000 * 10_000_000;
        let samples = vec![
            ProcessWrite { name: "brave.exe".to_string(), write_bytes: 1_250_000_000, creation_filetime: Some(created_1000s_ago), exe_path: None },
            ProcessWrite { name: "brave.exe".to_string(), write_bytes: 1_250_000_000, creation_filetime: Some(created_1000s_ago), exe_path: None },
            ProcessWrite { name: "b.csv".to_string(), write_bytes: 2_000_000_000, creation_filetime: None, exe_path: None },
            ProcessWrite { name: "idle.exe".to_string(), write_bytes: 0, creation_filetime: Some(created_1000s_ago), exe_path: None },
        ];
        let rolling = RollingWindow::new();
        let rows = rows_from_snapshot(&samples, 600_000_000_000_000, now, &rolling, 200_000_000.0, 10, 0.0, SortBy::WrittenBytes);
        assert_eq!(rows.len(), 3);
        assert_eq!(rows[0].name, "brave.exe");
        assert_eq!(rows[0].write_bytes, 2_500_000_000);
        assert_eq!(rows[0].processes, 2);
        assert_eq!(rows[0].life, "13%");
        assert_eq!(rows[1].name, "b.csv");
        assert_eq!(rows[1].life, "0.1%");
        assert_eq!(rows[2].name, "idle.exe");
        assert_eq!(rows[2].life, "under 0.1%");

        let small = rows_from_snapshot(&samples, 300_000_000_000_000, now, &rolling, 200_000_000.0, 10, 0.0, SortBy::WrittenBytes);
        assert_eq!(small[0].life, "26%");
        let limited = rows_from_snapshot(&samples, 600_000_000_000_000, now, &rolling, 200_000_000.0, 1, 0.0, SortBy::WrittenBytes);
        assert_eq!(limited.len(), 1);
        assert_eq!(limited[0].name, "brave.exe");
    }

    #[test]
    fn hide_under_mb_filters_rows() {
        let now = 200_000_000_000_000_000u64;
        let samples = vec![
            ProcessWrite { name: "big.exe".to_string(), write_bytes: 2_000_000_000, creation_filetime: None, exe_path: None },
            ProcessWrite { name: "small.exe".to_string(), write_bytes: 500_000, creation_filetime: None, exe_path: None },
        ];
        let rolling = RollingWindow::new();
        let rows = rows_from_snapshot(&samples, 600_000_000_000_000, now, &rolling, 200_000_000.0, 10, 1.0, SortBy::WrittenBytes);
        assert_eq!(rows.len(), 1);
        assert_eq!(rows[0].name, "big.exe");
    }
}