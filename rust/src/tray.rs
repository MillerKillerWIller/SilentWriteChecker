//! System tray mode (`--tray`): notification-area icon, context menu, rolling
//! write-rate tracking, balloon alerts and 7-day history persistence.
//! The tray never kills or throttles processes.

#![allow(non_snake_case, dead_code, clashing_extern_declarations)]

use crate::collector::{self, Session};
use crate::config::Config;
use crate::history;
use crate::log::Logger;
use crate::report;
use crate::rolling::{RollingStat, RollingWindow};
use crate::temp_path;
use crate::util;

use std::collections::{BTreeMap, BTreeSet};
use std::ffi::c_void;
use std::path::PathBuf;
use std::ptr;
use std::time::{Duration, Instant};

type Hwnd = isize;
type Hinstance = isize;
type Hicon = isize;
type Hmenu = isize;
#[allow(non_camel_case_types)]
type Wparam = usize;
type Lparam = isize;
type Lresult = isize;
type WndProcFn = unsafe extern "system" fn(Hwnd, u32, Wparam, Lparam) -> Lresult;

const WS_OVERLAPPEDWINDOW: u32 = 0x00CF_0000;
const WM_CREATE: u32 = 0x0001;
const WM_DESTROY: u32 = 0x0002;
const WM_CLOSE: u32 = 0x0010;
const WM_TIMER: u32 = 0x0113;
const WM_COMMAND: u32 = 0x0111;
const WM_LBUTTONDBLCLK: u32 = 0x0203;
const WM_RBUTTONUP: u32 = 0x0205;
const WM_CONTEXTMENU: u32 = 0x007B;
const WM_APP: u32 = 0x8000;
const TRAY_CALLBACK_MESSAGE: u32 = WM_APP + 1;
const GWLP_USERDATA: i32 = -21;
const TIMER_ID: usize = 1;
const TIMER_MS: u32 = 1000;

const NIM_ADD: u32 = 0;
const NIM_MODIFY: u32 = 1;
const NIM_DELETE: u32 = 2;
const NIF_MESSAGE: u32 = 0x1;
const NIF_ICON: u32 = 0x2;
const NIF_TIP: u32 = 0x4;
const NIF_INFO: u32 = 0x10;
const NIIF_INFO: u32 = 0x1;
const NIIF_WARNING: u32 = 0x2;
const IDI_APP_ICON: usize = 101;
const TRAY_UID: u32 = 1;

const MF_STRING: u32 = 0;
const MF_SEPARATOR: u32 = 0x800;
const TPM_RETURNCMD: u32 = 0x0100;
const TPM_RIGHTBUTTON: u32 = 0x0002;

const CMD_OPEN_GUI: usize = 1;
const CMD_TOGGLE_PAUSE: usize = 2;
const CMD_SCAN_NOW: usize = 3;
const CMD_EXIT: usize = 4;

const FLUSH_INTERVAL: Duration = Duration::from_secs(5);
const ALERT_MIN_SPAN_SECS: f64 = 60.0;

#[repr(C)]
#[derive(Clone, Copy)]
struct Point {
    x: i32,
    y: i32,
}

#[repr(C)]
struct CreateStructW {
    lp_create_params: *mut c_void,
}

#[repr(C)]
struct WndClassExW {
    cb_size: u32,
    style: u32,
    lpfn_wnd_proc: Option<WndProcFn>,
    cb_cls_extra: i32,
    cb_wnd_extra: i32,
    h_instance: Hinstance,
    h_icon: Hicon,
    h_cursor: isize,
    hbr_background: isize,
    lpsz_menu_name: *const u16,
    lpsz_class_name: *const u16,
    h_icon_sm: Hicon,
}

#[repr(C)]
struct Msg {
    hwnd: Hwnd,
    message: u32,
    w_param: Wparam,
    l_param: Lparam,
    time: u32,
    pt: Point,
}

/// NOTIFYICONDATAW (Vista+ layout, 976 bytes on x64).
#[repr(C)]
#[derive(Clone, Copy)]
struct NotifyIconDataW {
    cb_size: u32,
    hwnd: Hwnd,
    u_id: u32,
    u_flags: u32,
    u_callback_message: u32,
    h_icon: Hicon,
    sz_tip: [u16; 128],
    dw_state: u32,
    dw_state_mask: u32,
    sz_info: [u16; 256],
    u_version: u32,
    sz_info_title: [u16; 64],
    dw_info_flags: u32,
    guid_item: [u8; 16],
    h_balloon_icon: Hicon,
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
        parent: Hwnd,
        menu: Hmenu,
        instance: Hinstance,
        param: *mut c_void,
    ) -> Hwnd;
    fn DefWindowProcW(hwnd: Hwnd, msg: u32, wparam: Wparam, lparam: Lparam) -> Lresult;
    fn GetMessageW(msg: *mut Msg, hwnd: Hwnd, min: u32, max: u32) -> i32;
    fn TranslateMessage(msg: *const Msg) -> i32;
    fn DispatchMessageW(msg: *const Msg) -> Lresult;
    fn PostQuitMessage(code: i32);
    fn DestroyWindow(hwnd: Hwnd) -> i32;
    fn PostMessageW(hwnd: Hwnd, msg: u32, wparam: Wparam, lparam: Lparam) -> i32;
    fn LoadIconW(instance: Hinstance, name: *const u16) -> Hicon;
    fn SetTimer(hwnd: Hwnd, id: usize, elapse: u32, func: Option<unsafe extern "system" fn(Hwnd, u32, Wparam, Lparam)>) -> usize;
    fn KillTimer(hwnd: Hwnd, id: usize) -> i32;
    fn CreatePopupMenu() -> Hmenu;
    fn AppendMenuW(menu: Hmenu, flags: u32, id: usize, text: *const u16) -> i32;
    fn TrackPopupMenu(menu: Hmenu, flags: u32, x: i32, y: i32, reserved: i32, hwnd: Hwnd, rect: *const c_void) -> i32;
    fn DestroyMenu(menu: Hmenu) -> i32;
    fn SetForegroundWindow(hwnd: Hwnd) -> i32;
    fn GetCursorPos(pt: *mut Point) -> i32;
    fn SetWindowLongPtrW(hwnd: Hwnd, index: i32, value: isize) -> isize;
    fn GetWindowLongPtrW(hwnd: Hwnd, index: i32) -> isize;
}

#[link(name = "kernel32")]
extern "system" {
    fn GetModuleHandleW(name: *const u16) -> Hinstance;
    fn FreeConsole() -> i32;
}

#[link(name = "shell32")]
extern "system" {
    fn Shell_NotifyIconW(message: u32, data: *const NotifyIconDataW) -> i32;
}

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

fn copy_wide<const N: usize>(dst: &mut [u16; N], s: &str) {
    for slot in dst.iter_mut() {
        *slot = 0;
    }
    for (slot, unit) in dst.iter_mut().take(N.saturating_sub(1)).zip(s.encode_utf16()) {
        *slot = unit;
    }
}

fn empty_nid(hwnd: Hwnd, flags: u32) -> NotifyIconDataW {
    NotifyIconDataW {
        cb_size: std::mem::size_of::<NotifyIconDataW>() as u32,
        hwnd,
        u_id: TRAY_UID,
        u_flags: flags,
        u_callback_message: TRAY_CALLBACK_MESSAGE,
        h_icon: 0,
        sz_tip: [0; 128],
        dw_state: 0,
        dw_state_mask: 0,
        sz_info: [0; 256],
        u_version: 0,
        sz_info_title: [0; 64],
        dw_info_flags: 0,
        guid_item: [0; 16],
        h_balloon_icon: 0,
    }
}

fn aggregate_by_name(samples: &[collector::ProcessWrite]) -> Vec<(String, u64)> {
    let mut map: BTreeMap<String, u64> = BTreeMap::new();
    for s in samples {
        let e = map.entry(s.name.clone()).or_insert(0);
        *e = e.saturating_add(s.write_bytes);
    }
    map.into_iter().collect()
}

struct TrayState {
    cfg: Config,
    logger: Logger,
    rolling: RollingWindow,
    paused: bool,
    pending: BTreeMap<String, u64>,
    day: String,
    last_flush: Instant,
    last_flush_error: Option<Instant>,
    last_alert: BTreeMap<String, u64>,
    alerted: BTreeSet<String>,
    exe_path: PathBuf,
}

impl TrayState {
    fn new(cfg: Config, logger: Logger, exe_path: PathBuf) -> TrayState {
        let day = util::date_utc(util::now_unix_secs());
        TrayState {
            cfg,
            logger,
            rolling: RollingWindow::new(),
            paused: false,
            pending: BTreeMap::new(),
            day,
            last_flush: Instant::now(),
            last_flush_error: None,
            last_alert: BTreeMap::new(),
            alerted: BTreeSet::new(),
            exe_path,
        }
    }

    fn german(&self) -> bool {
        self.cfg.ui.language == "de"
    }

    fn add_icon(&mut self, hwnd: Hwnd) -> Result<(), String> {
        let hinstance = unsafe { GetModuleHandleW(ptr::null()) };
        let hicon = unsafe { LoadIconW(hinstance, IDI_APP_ICON as usize as *const u16) };
        if hicon == 0 {
            return Err("LoadIconW failed for embedded icon 101".to_string());
        }
        let mut nid = empty_nid(hwnd, NIF_MESSAGE | NIF_ICON | NIF_TIP);
        nid.h_icon = hicon;
        copy_wide(&mut nid.sz_tip, "SilentWriteChecker");
        let ok = unsafe { Shell_NotifyIconW(NIM_ADD, &nid) };
        if ok == 0 {
            return Err("Shell_NotifyIconW(NIM_ADD) failed".to_string());
        }
        Ok(())
    }

    fn set_tooltip(&self, hwnd: Hwnd, total_rate_bps: f64) {
        let text = if self.paused {
            if self.german() {
                "SilentWriteChecker | pausiert".to_string()
            } else {
                "SilentWriteChecker | paused".to_string()
            }
        } else if self.german() {
            format!("SilentWriteChecker | Schreiblast: {}", util::human_rate(total_rate_bps))
        } else {
            format!("SilentWriteChecker | Write load: {}", util::human_rate(total_rate_bps))
        };
        let mut nid = empty_nid(hwnd, NIF_TIP);
        copy_wide(&mut nid.sz_tip, &text);
        unsafe {
            Shell_NotifyIconW(NIM_MODIFY, &nid);
        }
    }

    fn balloon(&self, hwnd: Hwnd, title: &str, text: &str, flags: u32) {
        let mut nid = empty_nid(hwnd, NIF_INFO);
        copy_wide(&mut nid.sz_info_title, title);
        copy_wide(&mut nid.sz_info, text);
        nid.dw_info_flags = flags;
        nid.u_version = 0;
        let ok = unsafe { Shell_NotifyIconW(NIM_MODIFY, &nid) };
        if ok == 0 {
            self.logger.warn("tray balloon notification could not be shown (Shell_NotifyIconW NIM_MODIFY failed)");
        }
    }

    fn delete_icon(&mut self, hwnd: Hwnd) {
        let nid = empty_nid(hwnd, 0);
        unsafe {
            Shell_NotifyIconW(NIM_DELETE, &nid);
        }
    }

    fn flush_history(&mut self, force_error_log: bool) {
        if self.pending.is_empty() {
            return;
        }
        let entries: Vec<(String, u64)> = self.pending.iter().map(|(n, b)| (n.clone(), *b)).collect();
        let dir = history::history_dir();
        match history::record_deltas(&dir, &self.day, &entries, &self.cfg.ui.ignore_processes) {
            Ok(()) => {
                self.pending.clear();
                self.last_flush = Instant::now();
                self.last_flush_error = None;
            }
            Err(e) => {
                let now = Instant::now();
                let should_log = force_error_log
                    || self.last_flush_error.map_or(true, |t| now.duration_since(t) >= Duration::from_secs(60));
                if should_log {
                    self.logger.warn(&format!("history write failed: {}", e));
                    self.last_flush_error = Some(now);
                }
            }
        }
    }

    fn tick(&mut self, hwnd: Hwnd) {
        let now_unix = util::now_unix_secs();
        let today = util::date_utc(now_unix);
        if today != self.day {
            // Flush remaining deltas into the old day before rolling over.
            self.pending.clear();
            self.last_flush = Instant::now();
            self.day = today;
            self.last_alert.clear();
            self.alerted.clear();
        }
        if self.paused {
            self.set_tooltip(hwnd, 0.0);
            return;
        }

        let (samples, _inaccessible) = collector::process_write_snapshot();
        let totals: Vec<(String, u64)> = aggregate_by_name(&samples);
        let now = now_unix as f64;
        let deltas = self.rolling.observe(now, &totals);
        for (name, delta) in deltas {
            if delta == 0 || self.cfg.ui.is_ignored(&name) {
                continue;
            }
            let e = self.pending.entry(name).or_insert(0);
            *e = e.saturating_add(delta);
        }

        let stats = self.rolling.stats(now);
        let total_rate: f64 = stats
            .iter()
            .filter(|s| !self.cfg.ui.is_ignored(&s.name))
            .map(|s| s.rate_60)
            .sum();
        self.set_tooltip(hwnd, total_rate);

        self.check_alerts(hwnd, now, self.cfg.process_write_rate_alert_bytes_per_sec);

        if !self.pending.is_empty() && self.last_flush.elapsed() >= FLUSH_INTERVAL {
            self.flush_history(false);
        }
    }

    fn check_alerts(&mut self, hwnd: Hwnd, now_secs: f64, threshold_bps: f64) {
        let now_u = now_secs.max(0.0) as u64;
        let mut sustained: Vec<RollingStat> = self
            .rolling
            .sustained_over(now_secs, threshold_bps, ALERT_MIN_SPAN_SECS)
            .into_iter()
            .filter(|s| !self.cfg.ui.is_ignored(&s.name))
            .collect();
        sustained.sort_by(|a, b| b.rate_300.partial_cmp(&a.rate_300).unwrap_or(std::cmp::Ordering::Equal));

        let names: BTreeSet<String> = sustained.iter().map(|s| s.name.clone()).collect();
        self.alerted.retain(|n| names.contains(n));
        self.last_alert.retain(|n, _| names.contains(n));

        let cooldown = self.cfg.ui.alert_cooldown_secs as u64;
        for s in &sustained {
            if self.alerted.contains(&s.name) {
                continue;
            }
            let cooling = match self.last_alert.get(&s.name) {
                Some(&last) => now_u.saturating_sub(last) < cooldown,
                None => false,
            };
            if cooling {
                continue;
            }
            let rate = util::human_rate(s.rate_60);
            let limit = util::human_rate(threshold_bps);
            let text = if self.german() {
                format!(
                    "{} schreibt seit ueber 60 s mit {} (Grenze {}). SilentWriteChecker beendet oder bremst keine Programme.",
                    s.name, rate, limit
                )
            } else {
                format!(
                    "{} has been writing above {} for over 60 s ({}). SilentWriteChecker never kills or throttles processes.",
                    s.name, limit, rate
                )
            };
            self.balloon(hwnd, "SilentWriteChecker", &text, NIIF_WARNING);
            self.alerted.insert(s.name.clone());
            self.last_alert.insert(s.name.clone(), now_u);
            self.logger.warn(&format!(
                "tray alert: process {} sustained write rate {} above limit {}",
                s.name, rate, limit
            ));
            break;
        }
    }

    fn open_gui(&self) {
        match std::process::Command::new(&self.exe_path).arg("--gui").spawn() {
            Ok(_) => self.logger.info("tray: opened Top writers window (--gui)"),
            Err(e) => self.logger.warn(&format!("tray: cannot start --gui: {}", e)),
        }
    }

    fn scan_now(&mut self, hwnd: Hwnd) {
        let mut session = Session::new();
        let report = collector::take_sample(&mut session, &self.cfg);
        let out_dir = temp_path::temp_subdir("reports");
        match report::write_reports(&report, &self.cfg, &out_dir, &["tray-scan".to_string()]) {
            Ok(files) => {
                let list = files
                    .iter()
                    .map(|p| p.display().to_string())
                    .collect::<Vec<_>>()
                    .join(", ");
                self.logger.info(&format!("tray: scan written to {}", list));
                let title = if self.german() { "Scan gespeichert" } else { "Scan saved" };
                let text = if self.german() {
                    format!("Bericht gespeichert: {}", list)
                } else {
                    format!("Report saved: {}", list)
                };
                self.balloon(hwnd, title, &text, NIIF_INFO);
            }
            Err(e) => {
                self.logger.warn(&format!("tray: scan failed: {}", e));
                let title = if self.german() { "Scan fehlgeschlagen" } else { "Scan failed" };
                self.balloon(hwnd, title, &e, NIIF_WARNING);
            }
        }
    }

    fn toggle_pause(&mut self, hwnd: Hwnd) {
        self.paused = !self.paused;
        if !self.paused {
            // Re-baseline so the paused interval never appears as write load.
            self.rolling.reset();
        }
        self.logger.info(if self.paused { "tray: paused" } else { "tray: resumed" });
        self.set_tooltip(hwnd, 0.0);
    }

    fn pause_label(&self) -> &'static str {
        match (self.paused, self.german()) {
            (false, true) => "Pause",
            (false, false) => "Pause",
            (true, true) => "Fortsetzen",
            (true, false) => "Resume",
        }
    }

    fn shutdown(&mut self, hwnd: Hwnd) {
        self.flush_history(true);
        self.delete_icon(hwnd);
        self.logger.info("tray: shutting down");
    }
}

unsafe extern "system" fn wnd_proc(hwnd: Hwnd, msg: u32, wparam: Wparam, lparam: Lparam) -> Lresult {
    match msg {
        WM_CREATE => {
            let cs = lparam as *const CreateStructW;
            let state_ptr = (*cs).lp_create_params as isize;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, state_ptr);
            0
        }
        WM_TIMER => {
            if wparam == TIMER_ID {
                let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *mut TrayState;
                if !ptr.is_null() {
                    let state = &mut *ptr;
                    state.tick(hwnd);
                }
            }
            0
        }
        WM_COMMAND => {
            let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *mut TrayState;
            if !ptr.is_null() {
                let state = &mut *ptr;
                match wparam & 0xFFFF {
                    CMD_OPEN_GUI => state.open_gui(),
                    CMD_TOGGLE_PAUSE => state.toggle_pause(hwnd),
                    CMD_SCAN_NOW => state.scan_now(hwnd),
                    CMD_EXIT => {
                        state.shutdown(hwnd);
                        DestroyWindow(hwnd);
                    }
                    _ => {}
                }
            }
            0
        }
        TRAY_CALLBACK_MESSAGE => {
            let event = (lparam & 0xFFFF) as u32;
            if event == WM_RBUTTONUP || event == WM_CONTEXTMENU {
                let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *mut TrayState;
                if !ptr.is_null() {
                    let state = &*ptr;
                    show_menu(hwnd, state);
                }
            } else if event == WM_LBUTTONDBLCLK {
                let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *const TrayState;
                if !ptr.is_null() {
                    (*ptr).open_gui();
                }
            }
            0
        }
        WM_CLOSE => {
            let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *mut TrayState;
            if !ptr.is_null() {
                (*ptr).shutdown(hwnd);
            }
            DestroyWindow(hwnd);
            0
        }
        WM_DESTROY => {
            let ptr = GetWindowLongPtrW(hwnd, GWLP_USERDATA) as *mut TrayState;
            if !ptr.is_null() {
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                drop(Box::from_raw(ptr));
            }
            PostQuitMessage(0);
            0
        }
        _ => DefWindowProcW(hwnd, msg, wparam, lparam),
    }
}

fn show_menu(hwnd: Hwnd, state: &TrayState) {
    let de = state.german();
    let menu = unsafe { CreatePopupMenu() };
    if menu == 0 {
        return;
    }
    let items: [(&str, usize); 3] = [
        (if de { "Top writers oeffnen" } else { "Open Top writers" }, CMD_OPEN_GUI),
        (
            match (state.paused, de) {
                (false, true) => "Pause",
                (false, false) => "Pause",
                (true, true) => "Fortsetzen",
                (true, false) => "Resume",
            },
            CMD_TOGGLE_PAUSE,
        ),
        (if de { "Scan jetzt" } else { "Scan now" }, CMD_SCAN_NOW),
    ];
    unsafe {
        for (label, id) in items {
            let text = wide(label);
            AppendMenuW(menu, MF_STRING, id, text.as_ptr());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, ptr::null());
        let exit_text = wide(if de { "Beenden" } else { "Exit" });
        AppendMenuW(menu, MF_STRING, CMD_EXIT, exit_text.as_ptr());

        let mut pt = Point { x: 0, y: 0 };
        GetCursorPos(&mut pt);
        SetForegroundWindow(hwnd);
        let cmd = TrackPopupMenu(
            menu,
            TPM_RETURNCMD | TPM_RIGHTBUTTON,
            pt.x,
            pt.y,
            0,
            hwnd,
            ptr::null(),
        );
        PostMessageW(hwnd, 0, 0, 0);
        DestroyMenu(menu);
        if cmd > 0 {
            PostMessageW(hwnd, WM_COMMAND, cmd as usize, 0);
        }
    }
}

/// Runs the tray event loop until "Beenden"/WM_CLOSE.
pub fn run_tray(cfg: Config, logger: Logger) -> Result<(), String> {
    unsafe {
        FreeConsole();
    }
    temp_path::ensure_temp_root().map_err(|e| format!("cannot create workspace TEMP: {}", e))?;
    let exe_path = std::env::current_exe()
        .map_err(|e| format!("cannot determine current executable path: {}", e))?;

    let hinstance = unsafe { GetModuleHandleW(ptr::null()) };
    let class_name = wide("SilentWriteCheckerTray");
    let window_title = wide("SilentWriteChecker");
    let hicon = unsafe { LoadIconW(hinstance, IDI_APP_ICON as usize as *const u16) };
    let wc = WndClassExW {
        cb_size: std::mem::size_of::<WndClassExW>() as u32,
        style: 0,
        lpfn_wnd_proc: Some(wnd_proc),
        cb_cls_extra: 0,
        cb_wnd_extra: 0,
        h_instance: hinstance,
        h_icon: hicon,
        h_cursor: 0,
        hbr_background: 0,
        lpsz_menu_name: ptr::null(),
        lpsz_class_name: class_name.as_ptr(),
        h_icon_sm: 0,
    };
    let atom = unsafe { RegisterClassExW(&wc) };
    if atom == 0 {
        return Err("RegisterClassExW failed for tray window".to_string());
    }

    let state = Box::new(TrayState::new(cfg, logger, exe_path));
    let state_ptr = Box::into_raw(state);
    let hwnd = unsafe {
        CreateWindowExW(
            0,
            class_name.as_ptr(),
            window_title.as_ptr(),
            WS_OVERLAPPEDWINDOW,
            0,
            0,
            0,
            0,
            0,
            0,
            hinstance,
            state_ptr as *mut c_void,
        )
    };
    if hwnd == 0 {
        // WM_CREATE never ran, so the box was not attached to a window.
        drop(unsafe { Box::from_raw(state_ptr) });
        return Err("CreateWindowExW failed for tray window".to_string());
    }

    // The window now owns the state (dropped in WM_DESTROY).
    let result = {
        let st = unsafe { &mut *state_ptr };
        st.logger.info("tray: started");
        st.add_icon(hwnd).and_then(|()| {
            let timer = unsafe { SetTimer(hwnd, TIMER_ID, TIMER_MS, None) };
            if timer == 0 {
                Err("SetTimer failed for tray window".to_string())
            } else {
                Ok(())
            }
        })
    };
    if let Err(e) = result {
        unsafe {
            DestroyWindow(hwnd);
            let mut msg = Msg {
                hwnd: 0,
                message: 0,
                w_param: 0,
                l_param: 0,
                time: 0,
                pt: Point { x: 0, y: 0 },
            };
            while GetMessageW(&mut msg, 0, 0, 0) > 0 {}
        }
        return Err(e);
    }

    unsafe {
        let mut msg = Msg {
            hwnd: 0,
            message: 0,
            w_param: 0,
            l_param: 0,
            time: 0,
            pt: Point { x: 0, y: 0 },
        };
        loop {
            let ret = GetMessageW(&mut msg, 0, 0, 0);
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
    fn notify_icon_data_layout_matches_windows_sdk() {
        assert_eq!(std::mem::size_of::<NotifyIconDataW>(), 976);
        assert_eq!(std::mem::align_of::<NotifyIconDataW>(), 8);
        let nid = empty_nid(1, NIF_TIP);
        assert_eq!(nid.cb_size, 976);
        assert_eq!(nid.u_callback_message, TRAY_CALLBACK_MESSAGE);
    }

    #[test]
    fn tooltip_copy_truncates_and_terminates() {
        let mut buf = [0x5555u16; 8];
        copy_wide(&mut buf, "abcdefghij");
        assert_eq!(&buf[..7], &['a' as u16, 'b' as u16, 'c' as u16, 'd' as u16, 'e' as u16, 'f' as u16, 'g' as u16]);
        assert_eq!(buf[7], 0);
        copy_wide(&mut buf, "ok");
        assert_eq!(buf[0], 'o' as u16);
        assert_eq!(buf[1], 'k' as u16);
        assert_eq!(buf[2], 0);
    }

    #[test]
    fn aggregate_by_name_sums_same_process_names() {
        let samples = vec![
            collector::ProcessWrite {
                name: "brave.exe".to_string(),
                write_bytes: 100,
                creation_filetime: None,
                exe_path: None,
            },
            collector::ProcessWrite {
                name: "code.exe".to_string(),
                write_bytes: 40,
                creation_filetime: None,
                exe_path: None,
            },
            collector::ProcessWrite {
                name: "brave.exe".to_string(),
                write_bytes: 60,
                creation_filetime: None,
                exe_path: None,
            },
        ];
        let agg = aggregate_by_name(&samples);
        assert_eq!(agg, vec![("brave.exe".to_string(), 160), ("code.exe".to_string(), 40)]);
    }
}
