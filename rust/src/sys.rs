//! Thin, hand-written Win32 FFI layer (no external crates).
#![allow(non_snake_case)]
#![allow(dead_code)] // complete Win32 constant set kept for reference

use std::ffi::c_void;
use std::os::windows::ffi::OsStrExt;
use std::path::Path;
use std::ptr;

pub type Handle = *mut c_void;

pub const INVALID_HANDLE_VALUE: Handle = -1isize as Handle;

pub const GENERIC_READ: u32 = 0x8000_0000;
pub const GENERIC_WRITE: u32 = 0x4000_0000;
pub const FILE_SHARE_READ: u32 = 0x0000_0001;
pub const FILE_SHARE_WRITE: u32 = 0x0000_0002;
pub const OPEN_EXISTING: u32 = 3;

pub const ERROR_FILE_NOT_FOUND: u32 = 2;
pub const ERROR_ACCESS_DENIED: u32 = 5;
pub const ERROR_NOT_SUPPORTED: u32 = 50;
pub const ERROR_INVALID_PARAMETER: u32 = 87;
pub const ERROR_INSUFFICIENT_BUFFER: u32 = 122;

pub const IOCTL_STORAGE_QUERY_PROPERTY: u32 = 0x002D_1400;
pub const IOCTL_DISK_PERFORMANCE: u32 = 0x0007_0020;
pub const IOCTL_DISK_GET_DRIVE_GEOMETRY_EX: u32 = 0x0007_00A0;
pub const IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS: u32 = 0x0056_0000;
/// CTL_CODE(IOCTL_SCSI_BASE=0x04, 0x040b, METHOD_BUFFERED, FILE_READ_ACCESS|FILE_WRITE_ACCESS)
pub const IOCTL_ATA_PASS_THROUGH: u32 = 0x0004_D02C;

pub const PROPERTY_STANDARD_QUERY: u32 = 0;
pub const STORAGE_DEVICE_PROPERTY: u32 = 0;
pub const STORAGE_DEVICE_SEEK_PENALTY_PROPERTY: u32 = 7;
pub const STORAGE_DEVICE_PROTOCOL_SPECIFIC_PROPERTY: u32 = 49;
pub const PROTOCOL_TYPE_NVME: u32 = 3;
pub const NVME_DATA_TYPE_LOG_PAGE: u32 = 2;

pub const PROCESS_QUERY_LIMITED_INFORMATION: u32 = 0x1000;
pub const TH32CS_SNAPPROCESS: u32 = 0x0000_0002;
pub const TOKEN_QUERY: u32 = 0x0008;
pub const TOKEN_ELEVATION_CLASS: u32 = 20;

pub const ATA_FLAGS_DRDY_REQUIRED: u16 = 0x01;
pub const ATA_FLAGS_DATA_IN: u16 = 0x02;

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct IoCounters {
    pub ReadOperationCount: u64,
    pub WriteOperationCount: u64,
    pub OtherOperationCount: u64,
    pub ReadTransferCount: u64,
    pub WriteTransferCount: u64,
    pub OtherTransferCount: u64,
}

#[repr(C)]
pub struct ProcessEntry32W {
    pub dwSize: u32,
    pub cntUsage: u32,
    pub th32ProcessID: u32,
    pub th32DefaultHeapID: usize,
    pub th32ModuleID: u32,
    pub cntThreads: u32,
    pub th32ParentProcessID: u32,
    pub pcPriClassBase: i32,
    pub dwFlags: u32,
    pub szExeFile: [u16; 260],
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct DiskPerformance {
    pub BytesRead: i64,
    pub BytesWritten: i64,
    pub ReadTime: i64,
    pub WriteTime: i64,
    pub IdleTime: i64,
    pub ReadCount: u32,
    pub WriteCount: u32,
    pub QueueDepth: u32,
    pub SplitCount: u32,
    pub QueryTime: i64,
    pub StorageDeviceNumber: u32,
    pub StorageManagerName: [u16; 8],
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct FileTime {
    pub dwLowDateTime: u32,
    pub dwHighDateTime: u32,
}

impl FileTime {
    pub fn to_u64(self) -> u64 {
        (self.dwLowDateTime as u64) | ((self.dwHighDateTime as u64) << 32)
    }
}

#[repr(C)]
pub struct OsVersionInfoW {
    pub dwOSVersionInfoSize: u32,
    pub dwMajorVersion: u32,
    pub dwMinorVersion: u32,
    pub dwBuildNumber: u32,
    pub dwPlatformId: u32,
    pub szCSDVersion: [u16; 128],
}

/// ATA_PASS_THROUGH_EX as defined in ntddscsi.h (x64 layout: 48 bytes).
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct AtaPassThroughEx {
    pub Length: u16,
    pub AtaFlags: u16,
    pub PathId: u8,
    pub TargetId: u8,
    pub Lun: u8,
    pub ReservedAsUchar: u8,
    pub DataTransferLength: u32,
    pub TimeOutValue: u32,
    pub ReservedAsUlong: u32,
    pub DataBufferOffset: usize,
    pub PreviousTaskFile: [u8; 8],
    pub CurrentTaskFile: [u8; 8],
}

#[link(name = "kernel32")]
extern "system" {
    pub fn CreateFileW(
        lpFileName: *const u16,
        dwDesiredAccess: u32,
        dwShareMode: u32,
        lpSecurityAttributes: *mut c_void,
        dwCreationDisposition: u32,
        dwFlagsAndAttributes: u32,
        hTemplateFile: Handle,
    ) -> Handle;
    pub fn CloseHandle(hObject: Handle) -> i32;
    pub fn DeviceIoControl(
        hDevice: Handle,
        dwIoControlCode: u32,
        lpInBuffer: *const c_void,
        nInBufferSize: u32,
        lpOutBuffer: *mut c_void,
        nOutBufferSize: u32,
        lpBytesReturned: *mut u32,
        lpOverlapped: *mut c_void,
    ) -> i32;
    pub fn GetDiskFreeSpaceExW(
        lpDirectoryName: *const u16,
        lpFreeBytesAvailableToCaller: *mut u64,
        lpTotalNumberOfBytes: *mut u64,
        lpTotalNumberOfFreeBytes: *mut u64,
    ) -> i32;
    pub fn GetProcessIoCounters(hProcess: Handle, lpIoCounters: *mut IoCounters) -> i32;
    pub fn OpenProcess(dwDesiredAccess: u32, bInheritHandle: i32, dwProcessId: u32) -> Handle;
    pub fn GetCurrentProcess() -> Handle;
    pub fn GetCurrentProcessId() -> u32;
    pub fn CreateToolhelp32Snapshot(dwFlags: u32, th32ProcessID: u32) -> Handle;
    pub fn Process32FirstW(hSnapshot: Handle, lppe: *mut ProcessEntry32W) -> i32;
    pub fn Process32NextW(hSnapshot: Handle, lppe: *mut ProcessEntry32W) -> i32;
    pub fn GetComputerNameW(lpBuffer: *mut u16, nSize: *mut u32) -> i32;
    pub fn GetLogicalDrives() -> u32;
    pub fn GetProcessTimes(
        hProcess: Handle,
        lpCreationTime: *mut FileTime,
        lpExitTime: *mut FileTime,
        lpKernelTime: *mut FileTime,
        lpUserTime: *mut FileTime,
    ) -> i32;
    pub fn QueryFullProcessImageNameW(
        hProcess: Handle,
        dwFlags: u32,
        lpExeName: *mut u16,
        lpdwSize: *mut u32,
    ) -> i32;
    pub fn GetLastError() -> u32;
}

#[link(name = "advapi32")]
extern "system" {
    pub fn OpenProcessToken(ProcessHandle: Handle, DesiredAccess: u32, TokenHandle: *mut Handle) -> i32;
    pub fn GetTokenInformation(
        TokenHandle: Handle,
        TokenInformationClass: u32,
        TokenInformation: *mut c_void,
        TokenInformationLength: u32,
        ReturnLength: *mut u32,
    ) -> i32;
    pub fn GetUserNameW(lpBuffer: *mut u16, pcbBuffer: *mut u32) -> i32;
}

#[link(name = "ntdll")]
extern "system" {
    pub fn RtlGetVersion(lpVersionInformation: *mut OsVersionInfoW) -> i32;
}

pub fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

fn path_wide(p: &Path) -> Vec<u16> {
    p.as_os_str().encode_wide().chain(std::iter::once(0)).collect()
}

pub struct OwnedHandle(pub Handle);

impl OwnedHandle {
    pub fn is_valid(&self) -> bool {
        !self.0.is_null() && self.0 != INVALID_HANDLE_VALUE
    }
}

impl Drop for OwnedHandle {
    fn drop(&mut self) {
        if self.is_valid() {
            unsafe {
                CloseHandle(self.0);
            }
        }
    }
}

/// Opens a device path (e.g. `\\.\PhysicalDrive0`) with the requested access.
pub fn open_device(path: &str, access: u32, share: u32) -> Result<OwnedHandle, u32> {
    let w = wide(path);
    let h = unsafe {
        CreateFileW(
            w.as_ptr(),
            access,
            share,
            ptr::null_mut(),
            OPEN_EXISTING,
            0,
            ptr::null_mut(),
        )
    };
    let owned = OwnedHandle(h);
    if owned.is_valid() {
        Ok(owned)
    } else {
        Err(unsafe { GetLastError() })
    }
}

pub fn device_io_control_raw(
    handle: Handle,
    code: u32,
    input: *const c_void,
    input_len: u32,
    output: *mut c_void,
    output_len: u32,
) -> Result<u32, u32> {
    let mut returned: u32 = 0;
    let ok = unsafe {
        DeviceIoControl(
            handle,
            code,
            input,
            input_len,
            output,
            output_len,
            &mut returned,
            ptr::null_mut(),
        )
    };
    if ok != 0 {
        Ok(returned)
    } else {
        Err(unsafe { GetLastError() })
    }
}

/// Generic ioctl with byte slices. Returns number of bytes written to `out`.
pub fn ioctl(handle: Handle, code: u32, input: &[u8], out: &mut [u8]) -> Result<u32, u32> {
    device_io_control_raw(
        handle,
        code,
        if input.is_empty() { ptr::null() } else { input.as_ptr() as *const c_void },
        input.len() as u32,
        if out.is_empty() { ptr::null_mut() } else { out.as_mut_ptr() as *mut c_void },
        out.len() as u32,
    )
}

/// Free bytes available, total bytes and total free bytes for a directory path.
pub fn disk_free_space(path: &Path) -> Result<(u64, u64, u64), u32> {
    let w = path_wide(path);
    let mut free_available: u64 = 0;
    let mut total: u64 = 0;
    let mut total_free: u64 = 0;
    let ok = unsafe { GetDiskFreeSpaceExW(w.as_ptr(), &mut free_available, &mut total, &mut total_free) };
    if ok != 0 {
        Ok((free_available, total, total_free))
    } else {
        Err(unsafe { GetLastError() })
    }
}

pub fn process_io_counters(pid: u32) -> Option<IoCounters> {
    unsafe {
        let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid);
        if h.is_null() {
            return None;
        }
        let mut counters = IoCounters::default();
        let ok = GetProcessIoCounters(h, &mut counters);
        CloseHandle(h);
        if ok != 0 {
            Some(counters)
        } else {
            None
        }
    }
}

/// Enumerates PIDs and executable names via a Toolhelp32 snapshot.
pub fn list_processes() -> Vec<(u32, String)> {
    let mut result = Vec::new();
    unsafe {
        let snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if snap.is_null() || snap == INVALID_HANDLE_VALUE {
            return result;
        }
        let mut entry: ProcessEntry32W = std::mem::zeroed();
        entry.dwSize = std::mem::size_of::<ProcessEntry32W>() as u32;
        let mut ok = Process32FirstW(snap, &mut entry);
        while ok != 0 {
            let name = utf16_to_string(&entry.szExeFile);
            result.push((entry.th32ProcessID, name));
            entry.dwSize = std::mem::size_of::<ProcessEntry32W>() as u32;
            ok = Process32NextW(snap, &mut entry);
        }
        CloseHandle(snap);
    }
    result
}

pub fn utf16_to_string(buf: &[u16]) -> String {
    let len = buf.iter().position(|&c| c == 0).unwrap_or(buf.len());
    String::from_utf16_lossy(&buf[..len])
}

pub fn is_elevated() -> bool {
    unsafe {
        let mut token: Handle = ptr::null_mut();
        if OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &mut token) == 0 {
            return false;
        }
        let mut elevated: u32 = 0;
        let mut ret_len: u32 = 0;
        let ok = GetTokenInformation(
            token,
            TOKEN_ELEVATION_CLASS,
            &mut elevated as *mut u32 as *mut c_void,
            std::mem::size_of::<u32>() as u32,
            &mut ret_len,
        );
        CloseHandle(token);
        ok != 0 && elevated != 0
    }
}

pub fn computer_name() -> String {
    let mut buf = [0u16; 256];
    let mut size = buf.len() as u32;
    let ok = unsafe { GetComputerNameW(buf.as_mut_ptr(), &mut size) };
    if ok != 0 {
        String::from_utf16_lossy(&buf[..size as usize])
    } else {
        "unknown".to_string()
    }
}

pub fn user_name() -> String {
    let mut buf = [0u16; 256];
    let mut size = buf.len() as u32;
    let ok = unsafe { GetUserNameW(buf.as_mut_ptr(), &mut size) };
    if ok != 0 {
        // size includes the terminating NUL
        let len = (size as usize).saturating_sub(1).min(buf.len());
        String::from_utf16_lossy(&buf[..len])
    } else {
        "unknown".to_string()
    }
}

pub fn os_version_string() -> String {
    let mut info = OsVersionInfoW {
        dwOSVersionInfoSize: std::mem::size_of::<OsVersionInfoW>() as u32,
        dwMajorVersion: 0,
        dwMinorVersion: 0,
        dwBuildNumber: 0,
        dwPlatformId: 0,
        szCSDVersion: [0; 128],
    };
    let status = unsafe { RtlGetVersion(&mut info) };
    if status == 0 {
        format!("Windows {}.{}.{}", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber)
    } else {
        "Windows (unknown version)".to_string()
    }
}

pub fn logical_drive_mask() -> u32 {
    unsafe { GetLogicalDrives() }
}

/// Human readable Win32 error text: symbolic name plus numeric code.
pub fn win32_error_name(code: u32) -> &'static str {
    match code {
        1 => "ERROR_INVALID_FUNCTION",
        2 => "ERROR_FILE_NOT_FOUND",
        5 => "ERROR_ACCESS_DENIED",
        32 => "ERROR_SHARING_VIOLATION",
        50 => "ERROR_NOT_SUPPORTED",
        87 => "ERROR_INVALID_PARAMETER",
        122 => "ERROR_INSUFFICIENT_BUFFER",
        1117 => "ERROR_IO_DEVICE",
        _ => "WIN32_ERROR",
    }
}

pub fn format_win32_error(code: u32) -> String {
    format!("{} ({})", win32_error_name(code), code)
}

/// Whether a Win32 error indicates "this device/controller does not support
/// the requested SMART mechanism" rather than a transient failure.
pub fn is_unsupported_error(code: u32) -> bool {
    matches!(code, 1 | 50 | 87 | 1117)
}

pub fn current_process_id() -> u32 {
    unsafe { GetCurrentProcessId() }
}

/// Process creation time as a Windows FILETIME (100 ns ticks since 1601-01-01 UTC).
/// Returns `None` when the process cannot be opened or queried.
pub fn process_creation_time(pid: u32) -> Option<u64> {
    unsafe {
        let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid);
        if h.is_null() {
            return None;
        }
        let mut creation = FileTime::default();
        let mut exit = FileTime::default();
        let mut kernel = FileTime::default();
        let mut user = FileTime::default();
        let ok = GetProcessTimes(h, &mut creation, &mut exit, &mut kernel, &mut user);
        CloseHandle(h);
        if ok != 0 {
            Some(creation.to_u64())
        } else {
            None
        }
    }
}

/// Full image path of a process (e.g. `C:\...\brave.exe`), if accessible.
pub fn process_exe_path(pid: u32) -> Option<String> {
    unsafe {
        let h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, 0, pid);
        if h.is_null() {
            return None;
        }
        let mut buf = [0u16; 1024];
        let mut size = buf.len() as u32;
        let ok = QueryFullProcessImageNameW(h, 0, buf.as_mut_ptr(), &mut size);
        CloseHandle(h);
        if ok != 0 && size > 0 {
            Some(String::from_utf16_lossy(&buf[..size as usize]))
        } else {
            None
        }
    }
}
