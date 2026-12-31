//! Native Win32/GDI "Top writers" window (no external crates).
//!
//! Opened when SilentWriteChecker is started without arguments or with
//! `--gui`. All CLI paths in `main.rs` bypass this module entirely.
#![allow(non_snake_case, dead_code)]

use std::cell::RefCell;
use std::ffi::c_void;
use std::ptr;
use std::time::{SystemTime, UNIX_EPOCH};

use crate::collector::{self, ProcessWrite};
use crate::config::Config;
use crate::temp_path;

type HWND = *mut c_void;
type HINSTANCE = *mut c_void;
type HICON = *mut c_void;
type HFONT = *mut c_void;
type HDC = *mut c_void;
type HBITMAP = *mut c_void;
type HBRUSH = *mut c_void;
type HPEN = *mut c_void;
type HGDIOBJ = *mut c_void;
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
const TIMER_MS: u32 = 5000;

const DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2: isize = -4;

// GDI text quality
const CLEARTYPE_QUALITY: u32 = 5;

// Palette (COLORREF = 0x00BBGGRR)
const fn rgb(r: u32, g: u32, b: u32) -> u32 {
    r | (g << 8) | (b << 16)
}
const COLOR_BG: u32 = rgb(0xF7, 0xF9, 0xFC);
const COLOR_TITLE: u32 = rgb(0x1D, 0x4E, 0xD8);
const COLOR_TEXT: u32 = rgb(0x1F, 0x29, 0x37);
const COLOR_MUTED: u32 = rgb(0x5B, 0x6B, 0x82);
const COLOR_FOOTER: u32 = rgb(0x66, 0x70, 0x85);
const COLOR_SEPARATOR: u32 = rgb(0xE2, 0xE8, 0xF0);
const COLOR_TRACK: u32 = rgb(0xE7, 0xEE, 0xF3);
const COLOR_TEAL: u32 = rgb(0x16, 0xA3, 0x7A);
const COLOR_PRIMARY: u32 = rgb(0x1D, 0x4E, 0xD8);
const COLOR_PRIMARY_HOVER: u32 = rgb(0x1E, 0x40, 0xAF);
const COLOR_PRIMARY_PRESSED: u32 = rgb(0x1E, 0x3A, 0x8A);
const COLOR_BTN_BORDER: u32 = rgb(0xCB, 0xD5, 0xE1);
const COLOR_BTN_HOVER: u32 = rgb(0xF1, 0xF5, 0xF9);
const COLOR_BTN_PRESSED: u32 = rgb(0xE2, 0xE8, 0xF0);
const COLOR_WHITE: u32 = rgb(0xFF, 0xFF, 0xFF);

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
    dwHoverTime: u32,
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

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

// ---------------------------------------------------------------------------
// Pure presentation logic (unit-tested)
// ---------------------------------------------------------------------------

#[derive(Clone, Debug, PartialEq)]
pub struct Aggregated {
    pub name: String,
    pub write_bytes: u64,
    pub day_bytes: f64,
    pub processes: u32,
}

#[derive(Clone, Debug, PartialEq)]
pub struct TopRow {
    pub name: String,
    pub write_bytes: u64,
    pub day_bytes: f64,
    pub processes: u32,
    pub life: String,
}

/// Groups equal process names, sums their writes and sorts by bytes written
/// (descending, ties by name ascending).
pub fn aggregate_processes(entries: &[(String, u64, f64)]) -> Vec<Aggregated> {
    use std::collections::BTreeMap;
    let mut grouped: BTreeMap<String, (u64, f64, u32)> = BTreeMap::new();
    for (name, write_bytes, day_bytes) in entries {
        let slot = grouped.entry(name.clone()).or_insert((0, 0.0, 0));
        slot.0 = slot.0.saturating_add(*write_bytes);
        slot.1 += *day_bytes;
        slot.2 += 1;
    }
    let mut rows: Vec<Aggregated> = grouped
        .into_iter()
        .map(|(name, (write_bytes, day_bytes, processes))| Aggregated {
            name,
            write_bytes,
            day_bytes,
            processes,
        })
        .collect();
    rows.sort_by(|a, b| {
        b.write_bytes
            .cmp(&a.write_bytes)
            .then_with(|| a.name.cmp(&b.name))
    });
    rows
}

/// Converts a raw GUI snapshot into aggregated rows. Pace = bytes written
/// since process start divided by process age; missing creation time falls
/// back to "one day" (day_bytes == write_bytes).
pub fn aggregate_snapshot(samples: &[ProcessWrite], now_filetime: u64) -> Vec<Aggregated> {
    let entries: Vec<(String, u64, f64)> = samples
        .iter()
        .map(|s| {
            let age_secs = match s.creation_filetime {
                Some(c) if now_filetime > c => (((now_filetime - c) as f64) / 10_000_000.0).max(1.0),
                _ => 86_400.0,
            };
            let day_bytes = s.write_bytes as f64 * 86_400.0 / age_secs;
            (s.name.clone(), s.write_bytes, day_bytes)
        })
        .collect();
    aggregate_processes(&entries)
}

pub fn rows_from_snapshot(
    samples: &[ProcessWrite],
    rated_tbw_bytes: u64,
    now_filetime: u64,
    limit: usize,
) -> Vec<TopRow> {
    aggregate_snapshot(samples, now_filetime)
        .into_iter()
        .take(limit)
        .map(|a| {
            let pct = ssd_percent_per_year(a.day_bytes, rated_tbw_bytes);
            TopRow {
                name: a.name,
                write_bytes: a.write_bytes,
                day_bytes: a.day_bytes,
                processes: a.processes,
                life: format_ssd_life(pct),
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
pub fn format_written(bytes: u64) -> String {
    const UNITS: [&str; 5] = ["B", "KB", "MB", "GB", "TB"];
    if bytes < 1000 {
        return format!("{} B", bytes);
    }
    let mut value = bytes as f64;
    let mut unit = 0usize;
    while value >= 1000.0 && unit + 1 < UNITS.len() {
        value /= 1000.0;
        unit += 1;
    }
    // Rounding can push 999.96 MB to 1000.0 MB; promote to the next unit.
    if unit + 1 < UNITS.len() && (value * 10.0).round() >= 10_000.0 {
        value /= 1000.0;
        unit += 1;
    }
    format!("{:.1} {}", value, UNITS[unit])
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
    aggregated: Vec<Aggregated>,
    max_bytes: u64,
    rated_tbw_bytes: u64,
    hover: Option<UiButton>,
    pressed: Option<UiButton>,
    tracking: bool,
    refresh_rect: Rect,
    close_rect: Rect,
}

impl GuiState {
    fn refresh_data(&mut self) {
        let cfg_path = temp_path::config_path();
        let rated = match Config::load_or_create(&cfg_path) {
            Ok((cfg, _)) => cfg.rated_tbw_bytes.max(1),
            Err(_) => Config::default().rated_tbw_bytes.max(1),
        };
        let (samples, _inaccessible) = collector::process_write_snapshot();
        self.aggregated = aggregate_snapshot(&samples, now_filetime());
        self.max_bytes = self.aggregated.first().map(|a| a.write_bytes).unwrap_or(0);
        self.rated_tbw_bytes = rated;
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
    SetBkMode(hdc, 1); // TRANSPARENT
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

const FOOTER_TEXT: &str = "SSD life/year is an estimate: how much of a typical 1 TB drive's rated life this pace would use in a year. Smaller drives wear faster. Writing a lot is not a fault by itself, and what programs write to files is not exactly what the SSD writes.";

unsafe fn draw_button(
    hdc: HDC,
    rect: Rect,
    label: &str,
    primary: bool,
    hovered: bool,
    pressed: bool,
    font: HFONT,
    s: f64,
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
        (fill, COLOR_BTN_BORDER, COLOR_TEXT)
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

    // Header
    let title_y = m - scaled(4.0, s);
    let title_h = scaled(36.0, s);
    let title_rect = Rect {
        left: m,
        top: title_y,
        right,
        bottom: title_y + title_h,
    };
    draw_text(
        hdc,
        "Most written in the last 7 days",
        title_rect,
        state.fonts.title,
        COLOR_TITLE,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
    );

    let sub_y = title_y + title_h;
    let sub_h = scaled(20.0, s);
    draw_text(
        hdc,
        "Current snapshot / process I/O since start - no 7-day history recorded yet",
        Rect {
            left: m,
            top: sub_y,
            right,
            bottom: sub_y + sub_h,
        },
        state.fonts.subtitle,
        COLOR_MUTED,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
    );

    // Column geometry
    let name_w = ((inner_w as f64) * 0.28) as i32;
    let bar_x = m + ((inner_w as f64) * 0.30) as i32;
    let bar_w = ((inner_w as f64) * 0.34) as i32;
    let written_right = m + ((inner_w as f64) * 0.80) as i32;

    // Column headers
    let col_y = sub_y + sub_h + scaled(14.0, s);
    let col_h = scaled(18.0, s);
    let col_rect = |left: i32, right_edge: i32, align_right: bool| -> Rect {
        if align_right {
            Rect {
                left: (right_edge - scaled(220.0, s)).max(left),
                top: col_y,
                right: right_edge,
                bottom: col_y + col_h,
            }
        } else {
            Rect {
                left,
                top: col_y,
                right: right_edge,
                bottom: col_y + col_h,
            }
        }
    };
    let col_flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    draw_text(
        hdc,
        "Process",
        col_rect(m, m + name_w, false),
        state.fonts.column,
        COLOR_MUTED,
        DT_LEFT | col_flags,
    );
    if bar_w > scaled(40.0, s) {
        draw_text(
            hdc,
            "Write volume",
            col_rect(bar_x, bar_x + bar_w, false),
            state.fonts.column,
            COLOR_MUTED,
            DT_LEFT | col_flags,
        );
    }
    draw_text(
        hdc,
        "Written",
        col_rect(0, written_right, true),
        state.fonts.column,
        COLOR_MUTED,
        DT_RIGHT | col_flags,
    );
    draw_text(
        hdc,
        "SSD life/year",
        col_rect(0, right, true),
        state.fonts.column,
        COLOR_MUTED,
        DT_RIGHT | col_flags,
    );

    let sep_y = col_y + col_h + scaled(6.0, s);
    fill_rect(
        hdc,
        Rect {
            left: m,
            top: sep_y,
            right,
            bottom: sep_y + 1,
        },
        COLOR_SEPARATOR,
    );

    // Buttons (bottom right)
    let btn_h = scaled(34.0, s);
    let btn_w = scaled(104.0, s);
    let btn_gap = scaled(10.0, s);
    let btn_y = h - m - btn_h;
    let close_rect = Rect {
        left: right - btn_w,
        top: btn_y,
        right,
        bottom: btn_y + btn_h,
    };
    let refresh_rect = Rect {
        left: close_rect.left - btn_gap - btn_w,
        top: btn_y,
        right: close_rect.left - btn_gap,
        bottom: btn_y + btn_h,
    };
    state.close_rect = close_rect;
    state.refresh_rect = refresh_rect;

    // Footer explanation text above the buttons
    let footer_h = measure_text_height(hdc, FOOTER_TEXT, inner_w, state.fonts.footer);
    let footer_bottom = btn_y - scaled(12.0, s);
    let footer_top = footer_bottom - footer_h;
    draw_text(
        hdc,
        FOOTER_TEXT,
        Rect {
            left: m,
            top: footer_top,
            right,
            bottom: footer_bottom,
        },
        state.fonts.footer,
        COLOR_FOOTER,
        DT_LEFT | DT_WORDBREAK | DT_TOP | DT_NOPREFIX,
    );

    // Rows
    let rows_top = sep_y + scaled(8.0, s);
    let rows_bottom = footer_top - scaled(12.0, s);
    let row_h = scaled(30.0, s);
    let visible = if row_h > 0 && rows_bottom > rows_top {
        ((rows_bottom - rows_top) / row_h) as usize
    } else {
        0
    };

    if state.aggregated.is_empty() {
        draw_text(
            hdc,
            "No process write data available.",
            Rect {
                left: m,
                top: rows_top,
                right,
                bottom: rows_top + row_h * 2,
            },
            state.fonts.row,
            COLOR_MUTED,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX,
        );
    } else if visible == 0 {
        return;
    }

    let row_font_px = 14.0 * s;
    let max_chars = ((name_w as f64) / (row_font_px * 0.58)).floor().max(4.0) as usize;
    let bar_h = scaled(10.0, s).max(4);
    let row_flags = DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;

    for (i, row) in state.aggregated.iter().take(visible).enumerate() {
        let top = rows_top + (i as i32) * row_h;
        let center = top + row_h / 2;
        let name = truncate_name(&row.name, max_chars);
        draw_text(
            hdc,
            &name,
            Rect {
                left: m,
                top,
                right: m + name_w,
                bottom: top + row_h,
            },
            state.fonts.row,
            COLOR_TEXT,
            DT_LEFT | row_flags,
        );

        let track = Rect {
            left: bar_x,
            top: center - bar_h / 2,
            right: bar_x + bar_w,
            bottom: center - bar_h / 2 + bar_h,
        };
        fill_round_rect(hdc, track, bar_h / 2, COLOR_TRACK, None);
        if state.max_bytes > 0 && row.write_bytes > 0 && bar_w > 0 {
            let ratio = row.write_bytes as f64 / state.max_bytes as f64;
            let fill_w = ((bar_w as f64) * ratio).round() as i32;
            let fill_w = fill_w.clamp(bar_h, bar_w);
            let fill = Rect {
                left: bar_x,
                top: track.top,
                right: bar_x + fill_w,
                bottom: track.bottom,
            };
            fill_round_rect(hdc, fill, bar_h / 2, COLOR_TEAL, None);
        }

        let written = format_written(row.write_bytes);
        draw_text(
            hdc,
            &written,
            Rect {
                left: (written_right - scaled(200.0, s)).max(m),
                top,
                right: written_right,
                bottom: top + row_h,
            },
            state.fonts.row,
            COLOR_TEXT,
            DT_RIGHT | row_flags,
        );

        let pct = ssd_percent_per_year(row.day_bytes, state.rated_tbw_bytes);
        let life = format_ssd_life(pct);
        draw_text(
            hdc,
            &life,
            Rect {
                left: (right - scaled(180.0, s)).max(m),
                top,
                right,
                bottom: top + row_h,
            },
            state.fonts.row,
            COLOR_TEXT,
            DT_RIGHT | row_flags,
        );
    }

    // Buttons are drawn last so their rects stay on top of nothing else.
    draw_button(
        hdc,
        refresh_rect,
        "Refresh",
        false,
        state.hover == Some(UiButton::Refresh),
        state.pressed == Some(UiButton::Refresh),
        state.fonts.button,
        s,
    );
    draw_button(
        hdc,
        close_rect,
        "Close",
        true,
        state.hover == Some(UiButton::Close),
        state.pressed == Some(UiButton::Close),
        state.fonts.button,
        s,
    );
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

    fill_rect(
        mem,
        Rect {
            left: 0,
            top: 0,
            right: w,
            bottom: h,
        },
        COLOR_BG,
    );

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

unsafe extern "system" fn wnd_proc(hwnd: HWND, msg: u32, wparam: WPARAM, lparam: LPARAM) -> LRESULT {
    match msg {
        WM_CREATE => {
            let dpi = {
                let d = GetDpiForWindow(hwnd);
                if d == 0 {
                    96
                } else {
                    d
                }
            };
            let mut state = GuiState {
                hwnd,
                dpi,
                fonts: Fonts::create(dpi),
                aggregated: Vec::new(),
                max_bytes: 0,
                rated_tbw_bytes: 600_000_000_000_000,
                hover: None,
                pressed: None,
                tracking: false,
                refresh_rect: Rect::default(),
                close_rect: Rect::default(),
            };
            state.refresh_data();
            STATE.with(|cell| *cell.borrow_mut() = Some(state));
            SetTimer(hwnd, TIMER_ID, TIMER_MS, ptr::null_mut());
            0
        }
        WM_TIMER => {
            if wparam == TIMER_ID {
                STATE.with(|cell| {
                    if let Some(state) = cell.borrow_mut().as_mut() {
                        state.refresh_data();
                    }
                });
                invalidate(hwnd);
            }
            0
        }
        WM_ERASEBKGND => 1,
        WM_PAINT => {
            paint(hwnd);
            0
        }
        WM_SIZE => {
            invalidate(hwnd);
            0
        }
        WM_GETMINMAXINFO => {
            let s = STATE.with(|cell| {
                cell.borrow()
                    .as_ref()
                    .map(|st| st.dpi as f64 / 96.0)
                    .unwrap_or(1.0)
            });
            let info = lparam as *mut MinMaxInfo;
            if !info.is_null() {
                (*info).ptMinTrackSize = Point {
                    x: scaled(680.0, s),
                    y: scaled(480.0, s),
                };
            }
            0
        }
        WM_MOUSEMOVE => {
            let (x, y) = mouse_xy(lparam);
            let mut need_invalidate = false;
            STATE.with(|cell| {
                if let Some(state) = cell.borrow_mut().as_mut() {
                    let hit = state.hit_button(x, y);
                    if hit != state.hover {
                        state.hover = hit;
                        need_invalidate = true;
                    }
                    if !state.tracking {
                        let mut tme = TrackMouseEventS {
                            cbSize: std::mem::size_of::<TrackMouseEventS>() as u32,
                            dwFlags: TME_LEAVE,
                            hwndTrack: hwnd,
                            dwHoverTime: 0,
                        };
                        TrackMouseEvent(&mut tme);
                        state.tracking = true;
                    }
                }
            });
            if need_invalidate {
                invalidate(hwnd);
            }
            0
        }
        WM_MOUSELEAVE => {
            STATE.with(|cell| {
                if let Some(state) = cell.borrow_mut().as_mut() {
                    state.tracking = false;
                    state.hover = None;
                    state.pressed = None;
                }
            });
            invalidate(hwnd);
            0
        }
        WM_LBUTTONDOWN => {
            let (x, y) = mouse_xy(lparam);
            STATE.with(|cell| {
                if let Some(state) = cell.borrow_mut().as_mut() {
                    state.pressed = state.hit_button(x, y);
                }
            });
            0
        }
        WM_LBUTTONUP => {
            let (x, y) = mouse_xy(lparam);
            let clicked = STATE.with(|cell| {
                let mut guard = cell.borrow_mut();
                match guard.as_mut() {
                    Some(state) => {
                        let hit = state.hit_button(x, y);
                        let clicked = if state.pressed.is_some() && state.pressed == hit {
                            hit
                        } else {
                            None
                        };
                        state.pressed = None;
                        clicked
                    }
                    None => None,
                }
            });
            match clicked {
                Some(UiButton::Close) => {
                    PostMessageW(hwnd, WM_CLOSE, 0, 0);
                }
                Some(UiButton::Refresh) => {
                    STATE.with(|cell| {
                        if let Some(state) = cell.borrow_mut().as_mut() {
                            state.refresh_data();
                        }
                    });
                    invalidate(hwnd);
                }
                None => {}
            }
            0
        }
        WM_SETCURSOR => {
            if (lparam & 0xFFFF) as u32 == 1 {
                // HTCLIENT
                let hovering = STATE.with(|cell| {
                    cell.borrow()
                        .as_ref()
                        .map(|st| st.hover.is_some())
                        .unwrap_or(false)
                });
                let id = if hovering { IDC_HAND } else { IDC_ARROW };
                let cursor = LoadCursorW(ptr::null_mut(), id as usize as *const u16);
                SetCursor(cursor);
                return 1;
            }
            DefWindowProcW(hwnd, msg, wparam, lparam)
        }
        WM_KEYDOWN => {
            if wparam == VK_ESCAPE {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
            } else if wparam == VK_F5 {
                STATE.with(|cell| {
                    if let Some(state) = cell.borrow_mut().as_mut() {
                        state.refresh_data();
                    }
                });
                invalidate(hwnd);
            }
            0
        }
        WM_DPICHANGED => {
            let new_dpi = (wparam & 0xFFFF) as u32;
            STATE.with(|cell| {
                if let Some(state) = cell.borrow_mut().as_mut() {
                    state.set_dpi(new_dpi);
                }
            });
            let suggested = lparam as *const Rect;
            if !suggested.is_null() {
                let r = *suggested;
                SetWindowPos(
                    hwnd,
                    ptr::null_mut(),
                    r.left,
                    r.top,
                    r.right - r.left,
                    r.bottom - r.top,
                    SWP_NOZORDER | SWP_NOACTIVATE,
                );
            }
            invalidate(hwnd);
            0
        }
        WM_CLOSE => {
            DestroyWindow(hwnd);
            0
        }
        WM_DESTROY => {
            KillTimer(hwnd, TIMER_ID);
            STATE.with(|cell| {
                if let Some(mut state) = cell.borrow_mut().take() {
                    state.fonts.destroy();
                }
            });
            PostQuitMessage(0);
            0
        }
        _ => DefWindowProcW(hwnd, msg, wparam, lparam),
    }
}

/// Opens the "Top writers" window and blocks until it is closed.
/// Called only from the GUI entry path (`--gui` or no arguments).
pub fn run_gui() -> Result<(), String> {
    unsafe {
        // Detach from a console allocated for double-click launches so no empty
        // console window lingers behind the GUI. Errors are harmless (e.g. if
        // there is no console to free).
        FreeConsole();
        let _ = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }
    let _ = temp_path::ensure_temp_root();

    unsafe {
        let hinstance = GetModuleHandleW(ptr::null());
        let class_name = wide("SilentWriteCheckerTopWriters");
        let window_title = wide("Top writers");
        let icon = LoadIconW(hinstance, IDI_APP_ICON as usize as *const u16);
        let cursor = LoadCursorW(ptr::null_mut(), IDC_ARROW as usize as *const u16);

        let wc = WndClassExW {
            cbSize: std::mem::size_of::<WndClassExW>() as u32,
            style: 0,
            lpfnWndProc: Some(wnd_proc),
            cbClsExtra: 0,
            cbWndExtra: 0,
            hInstance: hinstance,
            hIcon: icon,
            hCursor: cursor,
            hbrBackground: ptr::null_mut(),
            lpszMenuName: ptr::null(),
            lpszClassName: class_name.as_ptr(),
            hIconSm: icon,
        };
        if RegisterClassExW(&wc) == 0 {
            return Err("RegisterClassExW failed".to_string());
        }

        let dpi = {
            let d = GetDpiForSystem();
            if d == 0 {
                96
            } else {
                d
            }
        };
        let s = dpi as f64 / 96.0;
        let width = scaled(920.0, s);
        let height = scaled(700.0, s);

        // Center inside the primary monitor's work area.
        let mut work = Rect {
            left: 0,
            top: 0,
            right: 1280,
            bottom: 800,
        };
        SystemParametersInfoW(
            SPI_GETWORKAREA,
            0,
            &mut work as *mut Rect as *mut c_void,
            0,
        );
        let win_w = width;
        let win_h = height;
        let x = work.left + ((work.right - work.left - win_w) / 2).max(0);
        let y = work.top + ((work.bottom - work.top - win_h) / 2).max(0);

        let hwnd = CreateWindowExW(
            0,
            class_name.as_ptr(),
            window_title.as_ptr(),
            WS_OVERLAPPEDWINDOW,
            x,
            y,
            win_w,
            win_h,
            ptr::null_mut(),
            ptr::null_mut(),
            hinstance,
            ptr::null_mut(),
        );
        if hwnd.is_null() {
            return Err("CreateWindowExW failed".to_string());
        }

        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);

        let mut msg: Msg = std::mem::zeroed();
        loop {
            let ret = GetMessageW(&mut msg, ptr::null_mut(), 0, 0);
            if ret <= 0 {
                break;
            }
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
        assert_eq!(format_written(0), "0 B");
        assert_eq!(format_written(999), "999 B");
        assert_eq!(format_written(1_000), "1.0 KB");
        assert_eq!(format_written(954_100_000), "954.1 MB");
        assert_eq!(format_written(105_200_000_000), "105.2 GB");
        assert_eq!(format_written(2_500_000_000_000), "2.5 TB");
        // 999.96 MB would round to "1000.0 MB"; promoted to GB instead.
        assert_eq!(format_written(999_960_000), "1.0 GB");
    }

    #[test]
    fn ssd_life_formatting_matches_spec() {
        assert_eq!(format_ssd_life(Some(0.05)), "under 0.1%");
        assert_eq!(format_ssd_life(Some(0.0999)), "under 0.1%");
        assert_eq!(format_ssd_life(Some(0.1)), "0.1%");
        assert_eq!(format_ssd_life(Some(0.9)), "0.9%");
        // 0.9375 must floor to 0.9 instead of displaying 1.0 (off by a full 0.1).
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
        // Multi-byte characters count as one character each.
        assert_eq!(truncate_name("äöüßäöüßäöüß", 7), "äöüß...");
        assert_eq!(truncate_name("äöüßäöüßäöüß", 7).chars().count(), 7);
    }

    #[test]
    fn aggregate_processes_sums_same_names_and_sorts_descending() {
        let entries = vec![
            ("brave.exe".to_string(), 600, 60.0),
            ("code.exe".to_string(), 500, 50.0),
            ("brave.exe".to_string(), 900, 90.0),
            ("tiny.exe".to_string(), 600, 600.0), // tie with brave.exe -> name asc
        ];
        let agg = aggregate_processes(&entries);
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
    fn snapshot_rows_use_process_age_and_configured_rated_tbw() {
        // Two 1.25 GB instances of brave.exe, each 1000 s old -> 2.5 GB in 1000 s.
        let now = 200_000_000_000_000_000u64;
        let created_1000s_ago = now - 1000 * 10_000_000;
        let samples = vec![
            ProcessWrite {
                name: "brave.exe".to_string(),
                write_bytes: 1_250_000_000,
                creation_filetime: Some(created_1000s_ago),
            },
            ProcessWrite {
                name: "brave.exe".to_string(),
                write_bytes: 1_250_000_000,
                creation_filetime: Some(created_1000s_ago),
            },
            ProcessWrite {
                name: "b.csv".to_string(),
                write_bytes: 2_000_000_000,
                creation_filetime: None, // unknown age -> treated as one day
            },
            ProcessWrite {
                name: "idle.exe".to_string(),
                write_bytes: 0,
                creation_filetime: Some(created_1000s_ago),
            },
        ];
        let rows = rows_from_snapshot(&samples, 600_000_000_000_000, now, 10);
        assert_eq!(rows.len(), 3);
        assert_eq!(rows[0].name, "brave.exe");
        assert_eq!(rows[0].write_bytes, 2_500_000_000);
        assert_eq!(rows[0].processes, 2);
        // 2.5 GB / 1000 s = 2.5 MB/s -> 216 GB/day -> 13.14 %/yr at 600 TB -> "13%"
        assert_eq!(rows[0].life, "13%");
        assert_eq!(rows[1].name, "b.csv");
        // 2 GB/day -> 0.12167 %/yr -> "0.1%"
        assert_eq!(rows[1].life, "0.1%");
        assert_eq!(rows[2].name, "idle.exe");
        assert_eq!(rows[2].life, "under 0.1%");

        // A smaller rated drive (300 TB) doubles the estimated yearly share.
        let small = rows_from_snapshot(&samples, 300_000_000_000_000, now, 10);
        assert_eq!(small[0].life, "26%");
        // Limit is applied after sorting.
        let limited = rows_from_snapshot(&samples, 600_000_000_000_000, now, 1);
        assert_eq!(limited.len(), 1);
        assert_eq!(limited[0].name, "brave.exe");
    }
}
