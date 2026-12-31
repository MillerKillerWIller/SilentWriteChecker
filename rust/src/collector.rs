//! Storage, SMART and write-telemetry collectors (Windows, no admin required
//! for NVMe SMART / disk telemetry; SATA SMART requires elevation).

use crate::alerts::{self, Alert};
use crate::config::Config;
use crate::sys::{self, Handle};
use crate::util;
use crate::wear::{self, WearInfo};
use std::collections::HashMap;
use std::time::Instant;

#[derive(Clone, Debug, PartialEq)]
pub struct AtaAttr {
    pub id: u32,
    pub name: String,
    pub value: u32,
    pub worst: u32,
    pub raw: u64,
}

#[derive(Clone, Debug, PartialEq)]
pub struct SmartInfo {
    pub source: String, // "nvme" | "ata" | "unavailable"
    pub status: String, // "ok" | "unsupported" | "privilege_required" | "error"
    pub error: Option<String>,
    pub temperature_c: Option<f64>,
    pub percentage_used: Option<f64>,
    pub data_units_written: Option<u64>,
    pub lifetime_writes_bytes: Option<u64>,
    pub power_on_hours: Option<u64>,
    pub power_cycles: Option<u64>,
    pub unsafe_shutdowns: Option<u64>,
    pub media_errors: Option<u64>,
    pub critical_warning: Option<u32>,
    /// ATA SMART READ DATA checksum (byte 511 = two's-complement sum of bytes
    /// 0..=510). `None` for NVMe and unavailable SMART data.
    pub checksum_valid: Option<bool>,
    pub attrs: Vec<AtaAttr>,
}

impl SmartInfo {
    pub fn unavailable(source: &str, status: &str, error: String) -> SmartInfo {
        SmartInfo {
            source: source.to_string(),
            status: status.to_string(),
            error: Some(error),
            temperature_c: None,
            percentage_used: None,
            data_units_written: None,
            lifetime_writes_bytes: None,
            power_on_hours: None,
            power_cycles: None,
            unsafe_shutdowns: None,
            media_errors: None,
            critical_warning: None,
            checksum_valid: None,
            attrs: Vec::new(),
        }
    }
}

#[derive(Clone, Debug, Default)]
pub struct Telemetry {
    pub status: String, // "ok" | "unavailable"
    pub error: Option<String>,
    pub bytes_read_total: u64,
    pub bytes_written_total: u64,
    pub read_count: u64,
    pub write_count: u64,
    pub bytes_read_delta: u64,
    pub bytes_written_delta: u64,
    pub read_bytes_per_sec: f64,
    pub write_bytes_per_sec: f64,
    pub elapsed_secs: f64,
}

#[derive(Clone, Debug)]
pub struct DiskSample {
    pub index: u32,
    pub model: String,
    pub serial: String,
    pub firmware: String,
    pub bus_type: String,
    pub is_ssd: Option<bool>,
    pub size_bytes: Option<u64>,
    pub smart: SmartInfo,
    pub telemetry: Telemetry,
    pub wear: WearInfo,
    pub alerts: Vec<Alert>,
}

#[derive(Clone, Debug)]
pub struct VolumeInfo {
    pub mount: String,
    pub disk_index: Option<u32>,
    pub extents_count: u32,
    pub size_bytes: u64,
    pub free_bytes: u64,
    pub used_percent: f64,
}

#[derive(Clone, Debug, PartialEq)]
pub struct ProcRow {
    pub pid: u32,
    pub name: String,
    pub read_bytes_total: u64,
    pub write_bytes_total: u64,
    pub bytes_read_delta: u64,
    pub bytes_written_delta: u64,
    pub read_bytes_per_sec: f64,
    pub write_bytes_per_sec: f64,
}

#[derive(Clone, Debug)]
pub struct AlertRecord {
    pub sample: u32,
    pub severity: &'static str,
    pub code: &'static str,
    pub message: String,
}

pub struct SampleReport {
    pub implementation: &'static str,
    pub version: &'static str,
    pub session_started_unix: f64,
    pub timestamp_utc: String,
    pub sample_index: u32,
    pub interval_secs: f64,
    pub disks: Vec<DiskSample>,
    pub volumes: Vec<VolumeInfo>,
    pub processes: Vec<ProcRow>,
    pub processes_inaccessible: u32,
    pub session_elapsed_secs: f64,
    pub session_total_written: u64,
    pub session_total_read: u64,
    pub session_avg_write_bps: f64,
    pub session_last_interval_written: u64,
    pub session_last_interval_secs: f64,
    pub session_last_interval_write_bps: f64,
    pub session_alerts: Vec<Alert>,
    pub alert_history: Vec<AlertRecord>,
}

// ---------------------------------------------------------------------------
// little-endian helpers
// ---------------------------------------------------------------------------

fn le16(b: &[u8], o: usize) -> u16 {
    u16::from_le_bytes([b[o], b[o + 1]])
}
fn le32(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes([b[o], b[o + 1], b[o + 2], b[o + 3]])
}
fn le64(b: &[u8], o: usize) -> u64 {
    let mut a = [0u8; 8];
    a.copy_from_slice(&b[o..o + 8]);
    u64::from_le_bytes(a)
}
fn le48(b: &[u8]) -> u64 {
    let mut v = 0u64;
    for i in (0..6).rev() {
        v = (v << 8) | b[i] as u64;
    }
    v
}
fn put_u32(b: &mut [u8], o: usize, v: u32) {
    b[o..o + 4].copy_from_slice(&v.to_le_bytes());
}

// ---------------------------------------------------------------------------
// SMART parsing (pure functions, unit-tested with synthetic buffers)
// ---------------------------------------------------------------------------

pub fn parse_nvme_smart_log(log: &[u8; 512]) -> SmartInfo {
    let temp_k = le16(log, 1);
    let temperature_c = if temp_k == 0 || temp_k == 0xFFFF {
        None
    } else {
        Some(temp_k as f64 - 273.15)
    };
    let data_units_written = le64(log, 48);
    SmartInfo {
        source: "nvme".to_string(),
        status: "ok".to_string(),
        error: None,
        temperature_c,
        percentage_used: Some(log[5] as f64),
        data_units_written: Some(data_units_written),
        lifetime_writes_bytes: Some(data_units_written.saturating_mul(512_000)),
        // NVMe SMART log: every counter is 16 bytes wide (128-bit LE, low 64 bits used here):
        // 64 Host Read Cmds, 80 Host Write Cmds, 96 Controller Busy Time, 112 Power Cycles,
        // 128 Power On Hours, 144 Unsafe Shutdowns, 160 Media/Data Integrity Errors.
        power_on_hours: Some(le64(log, 128)),
        power_cycles: Some(le64(log, 112)),
        unsafe_shutdowns: Some(le64(log, 144)),
        media_errors: Some(le64(log, 160)),
        critical_warning: Some(log[0] as u32),
        checksum_valid: None,
        attrs: Vec::new(),
    }
}

pub fn ata_attr_name(id: u32) -> String {
    let name = match id {
        5 => "Reallocated_Sector_Ct",
        9 => "Power_On_Hours",
        12 => "Power_Cycle_Count",
        177 => "Wear_Leveling_Count",
        194 => "Temperature_Celsius",
        197 => "Current_Pending_Sector",
        198 => "Offline_Uncorrectable",
        231 => "SSD_Life_Left",
        241 => "Total_LBAs_Written",
        242 => "Total_LBAs_Read",
        _ => return format!("Attr_{}", id),
    };
    name.to_string()
}

fn parse_ata_smart_log(log: &[u8; 512]) -> Result<SmartInfo, String> {
    let mut attrs = Vec::new();
    for i in 0..30usize {
        let o = 2 + i * 12;
        let id = log[o] as u32;
        if id == 0 {
            continue;
        }
        attrs.push(AtaAttr {
            id,
            name: ata_attr_name(id),
            value: log[o + 3] as u32,
            worst: log[o + 4] as u32,
            raw: le48(&log[o + 5..o + 11]),
        });
    }
    if attrs.is_empty() {
        return Err("ATA SMART data contains no attributes".to_string());
    }
    let raw_of = |id: u32| attrs.iter().find(|a| a.id == id).map(|a| a.raw);
    let lifetime_writes_bytes = raw_of(241).and_then(|raw| raw.checked_mul(512));
    let percentage_used = raw_of(231).and_then(|raw| {
        if raw <= 100 {
            Some(100.0 - raw as f64)
        } else {
            None
        }
    });
    let temperature_c = raw_of(194).and_then(|raw| {
        let t = (raw & 0xFF) as f64;
        if (1.0..=125.0).contains(&t) {
            Some(t)
        } else {
            None
        }
    });
    // ATA SMART READ DATA: byte 511 is the 8-bit two's complement of the sum
    // of bytes 0..=510, so a valid log sums to 0 modulo 256. A bad checksum is
    // reported but never discards otherwise parseable attributes.
    let checksum_valid = log.iter().fold(0u32, |acc, &b| acc + b as u32) % 256 == 0;
    Ok(SmartInfo {
        source: "ata".to_string(),
        status: "ok".to_string(),
        error: None,
        temperature_c,
        percentage_used,
        data_units_written: None,
        lifetime_writes_bytes,
        power_on_hours: raw_of(9),
        power_cycles: raw_of(12),
        unsafe_shutdowns: None,
        media_errors: None,
        critical_warning: None,
        checksum_valid: Some(checksum_valid),
        attrs,
    })
}

// ---------------------------------------------------------------------------
// SMART queries (device handles)
// ---------------------------------------------------------------------------

fn query_nvme_smart_log(handle: Handle) -> Result<[u8; 512], u32> {
    // Single in/out buffer: STORAGE_PROPERTY_QUERY header (8 bytes, with
    // AdditionalParameters) + STORAGE_PROTOCOL_SPECIFIC_DATA (40 bytes) + 512 data.
    const HEADER: usize = 8;
    const SPEC: usize = 40;
    const DATA_OFF: usize = HEADER + SPEC;
    let mut buf = [0u8; HEADER + SPEC + 512];
    put_u32(&mut buf, 0, sys::STORAGE_DEVICE_PROTOCOL_SPECIFIC_PROPERTY);
    put_u32(&mut buf, 4, sys::PROPERTY_STANDARD_QUERY);
    put_u32(&mut buf, HEADER + 0, sys::PROTOCOL_TYPE_NVME);
    put_u32(&mut buf, HEADER + 4, sys::NVME_DATA_TYPE_LOG_PAGE);
    put_u32(&mut buf, HEADER + 8, 0x02); // NVMe SMART / Health Information log page
    put_u32(&mut buf, HEADER + 12, 0); // sub value
    put_u32(&mut buf, HEADER + 16, SPEC as u32); // ProtocolDataOffset
    put_u32(&mut buf, HEADER + 20, 512); // ProtocolDataLength
    let ptr = buf.as_mut_ptr();
    let returned = sys::device_io_control_raw(
        handle,
        sys::IOCTL_STORAGE_QUERY_PROPERTY,
        ptr as *const std::ffi::c_void,
        buf.len() as u32,
        ptr as *mut std::ffi::c_void,
        buf.len() as u32,
    )?;
    if (returned as usize) < DATA_OFF {
        return Err(sys::ERROR_INVALID_PARAMETER);
    }
    let reply_off = le32(&buf, HEADER + 16) as usize;
    let reply_len = le32(&buf, HEADER + 20) as usize;
    if reply_off < SPEC || reply_len < 512 {
        return Err(sys::ERROR_INVALID_PARAMETER);
    }
    let start = HEADER + reply_off;
    if start + 512 > buf.len() {
        return Err(sys::ERROR_INVALID_PARAMETER);
    }
    let mut log = [0u8; 512];
    log.copy_from_slice(&buf[start..start + 512]);
    Ok(log)
}

fn query_ata_smart_log(index: u32) -> Result<[u8; 512], u32> {
    let path = format!(r"\\.\PhysicalDrive{}", index);
    // ATA pass-through requires read/write access to the device (admin only).
    let h = sys::open_device(&path, sys::GENERIC_READ | sys::GENERIC_WRITE, sys::FILE_SHARE_READ | sys::FILE_SHARE_WRITE)?;
    let hdr_size = std::mem::size_of::<sys::AtaPassThroughEx>();
    let mut buf = [0u8; 48 + 512];
    if hdr_size != 48 {
        return Err(sys::ERROR_INVALID_PARAMETER);
    }
    {
        let hdr = unsafe { &mut *(buf.as_mut_ptr() as *mut sys::AtaPassThroughEx) };
        hdr.Length = hdr_size as u16;
        hdr.AtaFlags = sys::ATA_FLAGS_DRDY_REQUIRED | sys::ATA_FLAGS_DATA_IN;
        hdr.DataTransferLength = 512;
        hdr.TimeOutValue = 5;
        hdr.DataBufferOffset = hdr_size; // offset from start of ATA_PASS_THROUGH_EX
        // SMART READ DATA: Features=0xD0, SectorCount=1, LBA low=1, CylLow=C2, CylHigh=4F, DriveHead=A0, Command=B0
        hdr.CurrentTaskFile = [0xD0, 0x01, 0x01, 0xC2, 0x4F, 0xA0, 0xB0, 0x00];
    }
    let ptr = buf.as_mut_ptr();
    sys::device_io_control_raw(
        h.0,
        sys::IOCTL_ATA_PASS_THROUGH,
        ptr as *const std::ffi::c_void,
        buf.len() as u32,
        ptr as *mut std::ffi::c_void,
        buf.len() as u32,
    )?;
    let mut log = [0u8; 512];
    log.copy_from_slice(&buf[hdr_size..hdr_size + 512]);
    Ok(log)
}

fn smart_error(source: &str, code: u32) -> SmartInfo {
    let err = sys::format_win32_error(code);
    if code == sys::ERROR_ACCESS_DENIED {
        let msg = if source == "ata" {
            format!("Administrator privileges are required for ATA SMART pass-through ({})", err)
        } else {
            format!("Access denied while reading SMART data ({})", err)
        };
        SmartInfo::unavailable(source, "privilege_required", msg)
    } else if sys::is_unsupported_error(code) {
        SmartInfo::unavailable(
            source,
            "unsupported",
            format!("{} SMART is not supported by this device/controller ({})", source.to_uppercase(), err),
        )
    } else {
        SmartInfo::unavailable(source, "error", format!("SMART query failed ({})", err))
    }
}

fn collect_smart(handle: Handle, disk_index: u32, bus_type: u32) -> SmartInfo {
    match bus_type {
        17 => match query_nvme_smart_log(handle) {
            Ok(log) => parse_nvme_smart_log(&log),
            Err(code) => smart_error("nvme", code),
        },
        11 | 3 | 10 => match query_ata_smart_log(disk_index) {
            Ok(log) => match parse_ata_smart_log(&log) {
                Ok(info) => info,
                Err(msg) => SmartInfo::unavailable("ata", "error", msg),
            },
            Err(code) => smart_error("ata", code),
        },
        other => SmartInfo::unavailable(
            "unavailable",
            "unsupported",
            format!("SMART collection is not supported for bus type {} ({})", other, bus_type_name(other)),
        ),
    }
}

// ---------------------------------------------------------------------------
// disk probing
// ---------------------------------------------------------------------------

pub fn bus_type_name(bus: u32) -> String {
    let name = match bus {
        1 => "SCSI",
        2 => "ATAPI",
        3 => "ATA",
        4 => "1394",
        5 => "SSA",
        6 => "Fibre",
        7 => "USB",
        8 => "RAID",
        9 => "iSCSI",
        10 => "SAS",
        11 => "SATA",
        12 => "SD",
        13 => "MMC",
        14 => "Virtual",
        15 => "FileBackedVirtual",
        16 => "Spaces",
        17 => "NVMe",
        18 => "SCM",
        19 => "UFS",
        _ => return format!("Unknown({})", bus),
    };
    name.to_string()
}

fn cstr_at(buf: &[u8], offset: u32) -> String {
    let off = offset as usize;
    if offset == 0 || off >= buf.len() {
        return String::new();
    }
    let slice = &buf[off..];
    let end = slice.iter().position(|&b| b == 0).unwrap_or(slice.len());
    String::from_utf8_lossy(&slice[..end]).trim().to_string()
}

fn query_device_descriptor(handle: Handle) -> Option<(String, String, String, String, u32)> {
    // STORAGE_PROPERTY_QUERY { PropertyId=0, QueryType=0, AdditionalParameters[1] }
    let query = [0u8; 12];
    let mut out = [0u8; 1024];
    let returned = sys::ioctl(handle, sys::IOCTL_STORAGE_QUERY_PROPERTY, &query, &mut out).ok()?;
    if returned < 36 {
        return None;
    }
    let vendor = cstr_at(&out, le32(&out, 12));
    let product = cstr_at(&out, le32(&out, 16));
    let firmware = cstr_at(&out, le32(&out, 20));
    let serial = cstr_at(&out, le32(&out, 24));
    let bus_type = le32(&out, 28);
    Some((vendor, product, firmware, serial, bus_type))
}

fn query_seek_penalty(handle: Handle) -> Option<bool> {
    // STORAGE_PROPERTY_QUERY { PropertyId=7 (StorageDeviceSeekPenaltyProperty), QueryType=0 }
    let mut query = [0u8; 12];
    put_u32(&mut query, 0, sys::STORAGE_DEVICE_SEEK_PENALTY_PROPERTY);
    let mut out = [0u8; 16];
    let returned = sys::ioctl(handle, sys::IOCTL_STORAGE_QUERY_PROPERTY, &query, &mut out).ok()?;
    if returned < 9 {
        return None;
    }
    Some(out[8] != 0) // IncursSeekPenalty (BOOLEAN)
}

fn query_disk_size(handle: Handle) -> Option<u64> {
    // IOCTL_DISK_GET_DRIVE_GEOMETRY_EX -> DISK_GEOMETRY_EX { DISK_GEOMETRY (24 bytes), DiskSize (8 bytes), Data[] }
    let mut out = [0u8; 256];
    let returned = sys::ioctl(handle, sys::IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, &[], &mut out).ok()?;
    if returned < 32 {
        return None;
    }
    let mut a = [0u8; 8];
    a.copy_from_slice(&out[24..32]);
    let size = i64::from_le_bytes(a);
    if size > 0 {
        Some(size as u64)
    } else {
        None
    }
}

fn collect_telemetry(handle: Handle) -> Telemetry {
    // DISK_PERFORMANCE (x64, 88 bytes): BytesRead i64 @0, BytesWritten i64 @8,
    // ReadCount u32 @40, WriteCount u32 @44.
    let mut out = [0u8; 128];
    match sys::ioctl(handle, sys::IOCTL_DISK_PERFORMANCE, &[], &mut out) {
        Ok(returned) if returned >= 56 => {
            let bytes_read = le64(&out, 0).min(i64::MAX as u64);
            let bytes_written = le64(&out, 8).min(i64::MAX as u64);
            Telemetry {
                status: "ok".to_string(),
                error: None,
                bytes_read_total: bytes_read,
                bytes_written_total: bytes_written,
                read_count: le32(&out, 40) as u64,
                write_count: le32(&out, 44) as u64,
                bytes_read_delta: 0,
                bytes_written_delta: 0,
                read_bytes_per_sec: 0.0,
                write_bytes_per_sec: 0.0,
                elapsed_secs: 0.0,
            }
        }
        Ok(_) => Telemetry {
            status: "unavailable".to_string(),
            error: Some("IOCTL_DISK_PERFORMANCE returned a short buffer".to_string()),
            bytes_read_total: 0,
            bytes_written_total: 0,
            read_count: 0,
            write_count: 0,
            bytes_read_delta: 0,
            bytes_written_delta: 0,
            read_bytes_per_sec: 0.0,
            write_bytes_per_sec: 0.0,
            elapsed_secs: 0.0,
        },
        Err(code) => Telemetry {
            status: "unavailable".to_string(),
            error: Some(format!("IOCTL_DISK_PERFORMANCE failed ({})", sys::format_win32_error(code))),
            bytes_read_total: 0,
            bytes_written_total: 0,
            read_count: 0,
            write_count: 0,
            bytes_read_delta: 0,
            bytes_written_delta: 0,
            read_bytes_per_sec: 0.0,
            write_bytes_per_sec: 0.0,
            elapsed_secs: 0.0,
        },
    }
}

fn probe_disk(index: u32, handle: Handle) -> DiskSample {
    let descriptor = query_device_descriptor(handle);
    let (vendor, product, firmware, serial, bus_type) = match descriptor {
        Some((v, p, f, s, b)) => (v, p, f, s, b),
        None => (String::new(), "Unknown".to_string(), String::new(), String::new(), 0),
    };
    let model = if vendor.is_empty() {
        if product.is_empty() { "Unknown".to_string() } else { product }
    } else {
        format!("{} {}", vendor, product)
    };
    let seek = query_seek_penalty(handle);
    let is_ssd = match seek {
        Some(incurs_seek_penalty) => Some(!incurs_seek_penalty),
        None => {
            if bus_type == 17 {
                Some(true)
            } else {
                None
            }
        }
    };
    DiskSample {
        index,
        model,
        serial,
        firmware,
        bus_type: bus_type_name(bus_type),
        is_ssd,
        size_bytes: query_disk_size(handle),
        smart: collect_smart(handle, index, bus_type),
        telemetry: collect_telemetry(handle),
        wear: WearInfo::not_evaluated(0),
        alerts: Vec::new(),
    }
}

pub fn collect_disks() -> Vec<DiskSample> {
    let mut disks = Vec::new();
    for index in 0..64u32 {
        let path = format!(r"\\.\PhysicalDrive{}", index);
        match sys::open_device(&path, 0, sys::FILE_SHARE_READ | sys::FILE_SHARE_WRITE) {
            Ok(h) => disks.push(probe_disk(index, h.0)),
            Err(_) => continue,
        }
    }
    disks
}

// ---------------------------------------------------------------------------
// volumes & processes
// ---------------------------------------------------------------------------

pub fn collect_volumes() -> Vec<VolumeInfo> {
    let mask = sys::logical_drive_mask();
    let mut out = Vec::new();
    for i in 0..26u32 {
        if mask & (1 << i) == 0 {
            continue;
        }
        let letter = (b'A' + i as u8) as char;
        let mount = format!("{}:\\", letter);
        let (free_avail, total, total_free) = match sys::disk_free_space(std::path::Path::new(&mount)) {
            Ok(v) => v,
            Err(_) => continue,
        };
        let mut disk_index = None;
        let mut extents_count = 0u32;
        let dev = format!(r"\\.\{}:", letter);
        if let Ok(h) = sys::open_device(&dev, 0, sys::FILE_SHARE_READ | sys::FILE_SHARE_WRITE) {
            let mut buf = [0u8; 1024];
            if let Ok(ret) = sys::ioctl(h.0, sys::IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, &[], &mut buf) {
                if ret >= 8 {
                    extents_count = le32(&buf, 0);
                    if extents_count > 0 && ret >= 16 {
                        disk_index = Some(le32(&buf, 8));
                    }
                }
            }
        }
        let used = total.saturating_sub(total_free);
        let used_percent = if total > 0 { used as f64 * 100.0 / total as f64 } else { 0.0 };
        out.push(VolumeInfo {
            mount,
            disk_index,
            extents_count,
            size_bytes: total,
            free_bytes: free_avail,
            used_percent,
        });
    }
    out
}

struct RawProc {
    pid: u32,
    name: String,
    read: u64,
    write: u64,
}

fn collect_processes_raw() -> (Vec<RawProc>, u32) {
    let mut raws = Vec::new();
    let mut inaccessible = 0u32;
    for (pid, name) in sys::list_processes() {
        if pid == 0 {
            inaccessible += 1;
            continue;
        }
        match sys::process_io_counters(pid) {
            Some(c) => raws.push(RawProc {
                pid,
                name,
                read: c.ReadTransferCount,
                write: c.WriteTransferCount,
            }),
            None => inaccessible += 1,
        }
    }
    (raws, inaccessible)
}

/// One process as shown in the GUI: cumulative bytes written since process
/// start plus the process creation time (FILETIME, 100 ns ticks since 1601).
pub struct ProcessWrite {
    pub name: String,
    pub write_bytes: u64,
    pub creation_filetime: Option<u64>,
    /// Full executable path when the process can be queried (used by the GUI to
    /// reveal the file in Explorer).
    pub exe_path: Option<String>,
}

/// Full, unaggregated process write snapshot for the GUI. Unlike
/// `take_sample`, this neither diffs against a previous sample nor truncates.
pub fn process_write_snapshot() -> (Vec<ProcessWrite>, u32) {
    let (raws, inaccessible) = collect_processes_raw();
    let rows = raws
        .into_iter()
        .map(|r| ProcessWrite {
            name: r.name,
            write_bytes: r.write,
            creation_filetime: sys::process_creation_time(r.pid),
            exe_path: sys::process_exe_path(r.pid),
        })
        .collect();
    (rows, inaccessible)
}

// ---------------------------------------------------------------------------
// session & sampling
// ---------------------------------------------------------------------------

pub struct Session {
    started_unix: f64,
    started_instant: Instant,
    last_instant: Option<Instant>,
    sample_index: u32,
    prev_disks: HashMap<u32, (u64, u64)>,
    prev_procs: HashMap<u32, (u64, u64)>,
    total_written: u64,
    total_read: u64,
    last_interval_written: u64,
    last_interval_read: u64,
    last_interval_secs: f64,
    alert_history: Vec<AlertRecord>,
}

impl Session {
    pub fn new() -> Session {
        Session {
            started_unix: util::now_unix(),
            started_instant: Instant::now(),
            last_instant: None,
            sample_index: 0,
            prev_disks: HashMap::new(),
            prev_procs: HashMap::new(),
            total_written: 0,
            total_read: 0,
            last_interval_written: 0,
            last_interval_read: 0,
            last_interval_secs: 0.0,
            alert_history: Vec::new(),
        }
    }

}

impl Default for Session {
    fn default() -> Self {
        Session::new()
    }
}

pub fn take_sample(session: &mut Session, cfg: &Config) -> SampleReport {
    let now = Instant::now();
    let generated_unix = util::now_unix();
    let interval_secs = match session.last_instant {
        Some(prev) => now.duration_since(prev).as_secs_f64(),
        None => 0.0,
    };
    session.sample_index += 1;
    let sample_index = session.sample_index;

    // --- disks ---
    let mut disks = collect_disks();
    let mut interval_written = 0u64;
    let mut interval_read = 0u64;
    for disk in disks.iter_mut() {
        let had_prev = session.prev_disks.contains_key(&disk.index);
        let (prev_r, prev_w) = session
            .prev_disks
            .insert(disk.index, (disk.telemetry.bytes_read_total, disk.telemetry.bytes_written_total))
            .unwrap_or((disk.telemetry.bytes_read_total, disk.telemetry.bytes_written_total));
        if disk.telemetry.status == "ok" && had_prev {
            disk.telemetry.bytes_read_delta = disk.telemetry.bytes_read_total.saturating_sub(prev_r);
            disk.telemetry.bytes_written_delta = disk.telemetry.bytes_written_total.saturating_sub(prev_w);
        }
        disk.telemetry.elapsed_secs = interval_secs;
        if interval_secs > 0.0 {
            disk.telemetry.read_bytes_per_sec = disk.telemetry.bytes_read_delta as f64 / interval_secs;
            disk.telemetry.write_bytes_per_sec = disk.telemetry.bytes_written_delta as f64 / interval_secs;
        }
        interval_written = interval_written.saturating_add(disk.telemetry.bytes_written_delta);
        interval_read = interval_read.saturating_add(disk.telemetry.bytes_read_delta);

        let observed = if interval_secs > 0.0 {
            Some(disk.telemetry.write_bytes_per_sec)
        } else {
            None
        };
        let wear = wear::evaluate(
            disk.is_ssd,
            cfg.rated_tbw_bytes,
            disk.smart.lifetime_writes_bytes,
            disk.smart.percentage_used,
            disk.smart.power_on_hours,
            observed,
        );
        disk.alerts = alerts::evaluate_disk(cfg, disk, &wear);
        disk.wear = wear;
    }
    session.total_written = session.total_written.saturating_add(interval_written);
    session.total_read = session.total_read.saturating_add(interval_read);
    session.last_interval_written = interval_written;
    session.last_interval_read = interval_read;
    session.last_interval_secs = interval_secs;
    session.last_instant = Some(now);

    // --- volumes ---
    let volumes = collect_volumes();

    // --- processes ---
    let (raw_procs, processes_inaccessible) = collect_processes_raw();
    let mut new_prev = HashMap::with_capacity(raw_procs.len());
    let mut rows = Vec::with_capacity(raw_procs.len());
    for p in raw_procs {
        let had_prev = session.prev_procs.contains_key(&p.pid);
        let (prev_r, prev_w) = session.prev_procs.get(&p.pid).copied().unwrap_or((p.read, p.write));
        new_prev.insert(p.pid, (p.read, p.write));
        let (dr, dw) = if had_prev {
            (p.read.saturating_sub(prev_r), p.write.saturating_sub(prev_w))
        } else {
            (0, 0)
        };
        let (rrate, wrate) = if interval_secs > 0.0 {
            (dr as f64 / interval_secs, dw as f64 / interval_secs)
        } else {
            (0.0, 0.0)
        };
        rows.push(ProcRow {
            pid: p.pid,
            name: p.name,
            read_bytes_total: p.read,
            write_bytes_total: p.write,
            bytes_read_delta: dr,
            bytes_written_delta: dw,
            read_bytes_per_sec: rrate,
            write_bytes_per_sec: wrate,
        });
    }
    session.prev_procs = new_prev;

    // --- session-level alerts (evaluated on the full, untruncated list) ---
    let session_alerts = alerts::evaluate_session(cfg, session.total_written, &rows, interval_secs);

    // --- alert history ---
    for disk in &disks {
        for a in &disk.alerts {
            session.alert_history.push(AlertRecord {
                sample: sample_index,
                severity: a.severity,
                code: a.code,
                message: a.message.clone(),
            });
        }
    }
    for a in &session_alerts {
        session.alert_history.push(AlertRecord {
            sample: sample_index,
            severity: a.severity,
            code: a.code,
            message: a.message.clone(),
        });
    }
    while session.alert_history.len() > 200 {
        session.alert_history.remove(0);
    }

    // --- top processes for the report ---
    rows.sort_by(|a, b| {
        b.bytes_written_delta
            .cmp(&a.bytes_written_delta)
            .then(b.write_bytes_total.cmp(&a.write_bytes_total))
            .then(
                b.write_bytes_per_sec
                    .partial_cmp(&a.write_bytes_per_sec)
                    .unwrap_or(std::cmp::Ordering::Equal),
            )
            .then(a.name.cmp(&b.name))
            .then(a.pid.cmp(&b.pid))
    });
    rows.truncate(cfg.max_processes);

    let elapsed = session.started_instant.elapsed().as_secs_f64();
    let avg_bps = if elapsed > 0.0 {
        session.total_written as f64 / elapsed
    } else {
        0.0
    };
    let last_bps = if interval_secs > 0.0 {
        interval_written as f64 / interval_secs
    } else {
        0.0
    };

    SampleReport {
        implementation: "rust",
        version: env!("CARGO_PKG_VERSION"),
        session_started_unix: session.started_unix,
        timestamp_utc: util::format_utc(generated_unix as u64),
        sample_index,
        interval_secs,
        disks,
        volumes,
        processes: rows,
        processes_inaccessible,
        session_elapsed_secs: elapsed,
        session_total_written: session.total_written,
        session_total_read: session.total_read,
        session_avg_write_bps: avg_bps,
        session_last_interval_written: interval_written,
        session_last_interval_secs: interval_secs,
        session_last_interval_write_bps: last_bps,
        session_alerts,
        alert_history: session.alert_history.clone(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn nvme_smart_log_parsing_matches_spec_offsets() {
        let mut log = [0u8; 512];
        log[0] = 0x00;
        log[1..3].copy_from_slice(&305u16.to_le_bytes());
        log[5] = 34; // percentage used
        log[48..56].copy_from_slice(&141_538_984u64.to_le_bytes()); // data units written
        log[112..120].copy_from_slice(&123u64.to_le_bytes()); // power cycles
        log[128..136].copy_from_slice(&4567u64.to_le_bytes()); // power on hours
        log[144..152].copy_from_slice(&7u64.to_le_bytes()); // unsafe shutdowns
        log[160..168].copy_from_slice(&2u64.to_le_bytes()); // media errors
        let s = parse_nvme_smart_log(&log);
        assert_eq!(s.status, "ok");
        assert_eq!(s.source, "nvme");
        assert_eq!(s.percentage_used, Some(34.0));
        assert_eq!(s.data_units_written, Some(141_538_984));
        assert_eq!(s.lifetime_writes_bytes, Some(141_538_984u64 * 512_000));
        assert_eq!(s.power_on_hours, Some(4567));
        assert_eq!(s.power_cycles, Some(123));
        assert_eq!(s.unsafe_shutdowns, Some(7));
        assert_eq!(s.media_errors, Some(2));
        assert_eq!(s.critical_warning, Some(0));
        let t = s.temperature_c.unwrap();
        assert!((t - 31.85).abs() < 1e-9, "temp={}", t);
    }

    #[test]
    fn nvme_zero_temperature_is_reported_as_none() {
        let log = [0u8; 512];
        assert_eq!(parse_nvme_smart_log(&log).temperature_c, None);
    }

    fn put_attr(log: &mut [u8; 512], slot: usize, id: u8, value: u8, worst: u8, raw: u64) {
        let o = 2 + slot * 12;
        log[o] = id;
        log[o + 3] = value;
        log[o + 4] = worst;
        for i in 0..6 {
            log[o + 5 + i] = ((raw >> (8 * i)) & 0xFF) as u8;
        }
    }

    #[test]
    fn ata_smart_log_parsing_extracts_attributes() {
        let mut log = [0u8; 512];
        log[0] = 0x00;
        log[1] = 0x10;
        put_attr(&mut log, 0, 5, 100, 100, 0);
        put_attr(&mut log, 1, 9, 99, 99, 1234);
        put_attr(&mut log, 2, 12, 98, 98, 42);
        put_attr(&mut log, 3, 194, 60, 50, 41);
        put_attr(&mut log, 4, 231, 100, 100, 76);
        put_attr(&mut log, 5, 241, 99, 99, 1_000_000);
        put_attr(&mut log, 6, 0, 0, 0, 0);
        let s = parse_ata_smart_log(&log).expect("parse ata");
        assert_eq!(s.source, "ata");
        assert_eq!(s.power_on_hours, Some(1234));
        assert_eq!(s.power_cycles, Some(42));
        assert_eq!(s.temperature_c, Some(41.0));
        assert_eq!(s.percentage_used, Some(24.0));
        assert_eq!(s.lifetime_writes_bytes, Some(1_000_000 * 512));
        assert_eq!(s.attrs.len(), 6);
        assert_eq!(s.attrs[0].name, "Reallocated_Sector_Ct");
        assert_eq!(s.attrs[5].name, "Total_LBAs_Written");
        assert_eq!(s.attrs[5].raw, 1_000_000);
    }

    #[test]
    fn ata_empty_log_is_an_error_not_a_fake_success() {
        let log = [0u8; 512];
        assert!(parse_ata_smart_log(&log).is_err());
    }

    #[test]
    fn ata_missing_optional_attributes_are_none_not_garbage() {
        let mut log = [0u8; 512];
        put_attr(&mut log, 0, 5, 100, 100, 0);
        let s = parse_ata_smart_log(&log).expect("parse ata");
        assert_eq!(s.attrs.len(), 1);
        assert_eq!(s.lifetime_writes_bytes, None);
        assert_eq!(s.percentage_used, None);
        assert_eq!(s.temperature_c, None);
        assert_eq!(s.power_on_hours, None);
        assert_eq!(s.power_cycles, None);
        assert_eq!(s.unsafe_shutdowns, None);
        assert_eq!(s.media_errors, None);
        assert_eq!(s.critical_warning, None);
    }

    #[test]
    fn ata_full_corrupt_table_is_parsed_safely() {
        // All 30 slots filled with 0xFF. The parser must stay robust on
        // arbitrary garbage (here the checksum is invalid too) and still
        // expose the raw attributes without discarding the data.
        let log = [0xFFu8; 512];
        let s = parse_ata_smart_log(&log).expect("garbage table still has ids");
        assert_eq!(s.attrs.len(), 30);
        assert!(s.attrs.iter().all(|a| a.id == 255 && a.name == "Attr_255" && a.raw == 0xFFFF_FFFF_FFFF));
        assert_eq!(s.attrs[29].id, 255);
        assert_eq!(s.lifetime_writes_bytes, None);
        assert_eq!(s.percentage_used, None);
        assert_eq!(s.temperature_c, None);
        assert_eq!(s.power_on_hours, None);
    }

    #[test]
    fn ata_duplicates_first_wins_and_out_of_range_values_ignored() {
        let mut log = [0u8; 512];
        put_attr(&mut log, 0, 231, 100, 100, 101); // > 100: not a valid life-left percentage
        put_attr(&mut log, 1, 231, 100, 100, 50); // duplicate must not override the first entry
        put_attr(&mut log, 2, 194, 50, 50, 0x0100); // low byte 0 -> invalid temperature
        put_attr(&mut log, 3, 241, 99, 99, 10);
        put_attr(&mut log, 4, 241, 99, 99, 20);
        let s = parse_ata_smart_log(&log).expect("parse ata");
        assert_eq!(s.attrs.len(), 5);
        assert_eq!(s.percentage_used, None);
        assert_eq!(s.temperature_c, None);
        assert_eq!(s.lifetime_writes_bytes, Some(10 * 512));

        let mut bounds = [0u8; 512];
        put_attr(&mut bounds, 0, 194, 50, 50, 126); // above 125 C -> ignored
        let b = parse_ata_smart_log(&bounds).expect("parse ata");
        assert_eq!(b.temperature_c, None);

        let mut life = [0u8; 512];
        put_attr(&mut life, 0, 231, 100, 100, 100);
        let l = parse_ata_smart_log(&life).expect("parse ata");
        assert_eq!(l.percentage_used, Some(0.0));
    }

    #[test]
    fn ata_smart_checksum_valid_and_invalid_keeps_data() {
        let mut log = [0u8; 512];
        put_attr(&mut log, 0, 194, 60, 50, 38);
        put_attr(&mut log, 1, 9, 99, 99, 4321);
        put_attr(&mut log, 2, 241, 99, 99, 2048);
        // Byte 511 = two's complement of the sum of bytes 0..=510.
        let sum: u32 = log[..511].iter().map(|&b| b as u32).sum();
        log[511] = (256 - (sum % 256)) as u8;
        assert_eq!(log.iter().fold(0u32, |acc, &b| acc + b as u32) % 256, 0);

        let valid = parse_ata_smart_log(&log).expect("valid checksum parses");
        assert_eq!(valid.checksum_valid, Some(true));
        assert_eq!(valid.temperature_c, Some(38.0));
        assert_eq!(valid.power_on_hours, Some(4321));
        assert_eq!(valid.lifetime_writes_bytes, Some(2048 * 512));

        // Corrupt only the checksum byte: data must still be parsed and exposed.
        let mut bad = log;
        bad[511] ^= 0x01;
        let invalid = parse_ata_smart_log(&bad).expect("bad checksum must not discard data");
        assert_eq!(invalid.checksum_valid, Some(false));
        assert_eq!(invalid.status, "ok");
        assert_eq!(invalid.temperature_c, Some(38.0));
        assert_eq!(invalid.power_on_hours, Some(4321));
        assert_eq!(invalid.lifetime_writes_bytes, Some(2048 * 512));
        assert_eq!(invalid.attrs.len(), 3);

        // NVMe / unavailable SMART entries do not have an ATA checksum.
        let nvme = parse_nvme_smart_log(&[0u8; 512]);
        assert_eq!(nvme.checksum_valid, None);
        assert_eq!(SmartInfo::unavailable("ata", "privilege_required", "x".to_string()).checksum_valid, None);
    }

    #[test]
    fn bus_names_and_error_mapping() {
        assert_eq!(bus_type_name(17), "NVMe");
        assert_eq!(bus_type_name(11), "SATA");
        assert_eq!(bus_type_name(7), "USB");
        assert_eq!(bus_type_name(99), "Unknown(99)");
        let priv_err = smart_error("ata", 5);
        assert_eq!(priv_err.status, "privilege_required");
        assert!(priv_err.error.unwrap().contains("ERROR_ACCESS_DENIED (5)"));
        let unsupported = smart_error("nvme", 87);
        assert_eq!(unsupported.status, "unsupported");
        let err = smart_error("nvme", 31);
        assert_eq!(err.status, "error");
    }
}
