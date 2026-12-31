//! Opt-in autostart via HKCU\Software\Microsoft\Windows\CurrentVersion\Run.
//! The registry value "SilentWriteChecker" points to `"<exe>" --tray`.
//! Per-user only: never needs administrator rights.

#![allow(dead_code)]

use std::ffi::c_void;
use std::ptr;

type Hkey = *mut c_void;

const HKEY_CURRENT_USER: usize = 0x8000_0001;
const KEY_QUERY_VALUE: u32 = 0x0001;
const KEY_SET_VALUE: u32 = 0x0002;
const REG_SZ: u32 = 1;
const ERROR_SUCCESS: i32 = 0;
const ERROR_FILE_NOT_FOUND: i32 = 2;

pub const RUN_KEY: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
pub const VALUE_NAME: &str = "SilentWriteChecker";

#[link(name = "advapi32")]
extern "system" {
    fn RegOpenKeyExW(hkey: Hkey, sub_key: *const u16, options: u32, sam: u32, result: *mut Hkey) -> i32;
    fn RegSetValueExW(
        hkey: Hkey,
        value_name: *const u16,
        reserved: u32,
        value_type: u32,
        data: *const u8,
        data_size: u32,
    ) -> i32;
    fn RegDeleteValueW(hkey: Hkey, value_name: *const u16) -> i32;
    fn RegQueryValueExW(
        hkey: Hkey,
        value_name: *const u16,
        reserved: *mut u32,
        value_type: *mut u32,
        data: *mut u8,
        data_size: *mut u32,
    ) -> i32;
    fn RegCloseKey(hkey: Hkey) -> i32;
}

struct RegKey(Hkey);

impl Drop for RegKey {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe {
                RegCloseKey(self.0);
            }
        }
    }
}

fn wide(s: &str) -> Vec<u16> {
    s.encode_utf16().chain(std::iter::once(0)).collect()
}

/// Command line stored in the Run value: quoted executable plus `--tray`.
pub fn autostart_command(exe_path: &str) -> String {
    format!("\"{}\" --tray", exe_path)
}

/// Decodes a REG_SZ / REG_EXPAND_SZ byte buffer (UTF-16LE, NUL-terminated).
pub fn decode_reg_sz(bytes: &[u8]) -> Option<String> {
    if bytes.len() < 2 || bytes.len() % 2 != 0 {
        return None;
    }
    let units: Vec<u16> = bytes
        .chunks_exact(2)
        .map(|c| u16::from_le_bytes([c[0], c[1]]))
        .take_while(|&u| u != 0)
        .collect();
    if units.is_empty() {
        return None;
    }
    Some(String::from_utf16_lossy(&units))
}

fn open_run_key(sam: u32) -> Result<RegKey, String> {
    let sub = wide(RUN_KEY);
    let mut hkey: Hkey = ptr::null_mut();
    let rc = unsafe { RegOpenKeyExW(HKEY_CURRENT_USER as Hkey, sub.as_ptr(), 0, sam, &mut hkey) };
    if rc != ERROR_SUCCESS {
        return Err(format!("cannot open HKCU\\{} (Win32 error {})", RUN_KEY, rc));
    }
    Ok(RegKey(hkey))
}

/// Current autostart command, or None when the value does not exist.
pub fn query_autostart() -> Result<Option<String>, String> {
    let key = open_run_key(KEY_QUERY_VALUE)?;
    let name = wide(VALUE_NAME);
    let mut value_type: u32 = 0;
    let mut size: u32 = 0;
    let rc = unsafe {
        RegQueryValueExW(
            key.0,
            name.as_ptr(),
            ptr::null_mut(),
            &mut value_type,
            ptr::null_mut(),
            &mut size,
        )
    };
    if rc == ERROR_FILE_NOT_FOUND {
        return Ok(None);
    }
    if rc != ERROR_SUCCESS {
        return Err(format!("cannot query autostart value (Win32 error {})", rc));
    }
    let mut buf = vec![0u8; size as usize];
    let rc = unsafe {
        RegQueryValueExW(
            key.0,
            name.as_ptr(),
            ptr::null_mut(),
            &mut value_type,
            buf.as_mut_ptr(),
            &mut size,
        )
    };
    if rc != ERROR_SUCCESS {
        return Err(format!("cannot read autostart value (Win32 error {})", rc));
    }
    if value_type != REG_SZ && value_type != 2 {
        return Err(format!("autostart value has unexpected registry type {}", value_type));
    }
    buf.truncate(size as usize);
    Ok(decode_reg_sz(&buf))
}

/// Adds or removes the Run entry. Removing a missing value is not an error.
pub fn set_autostart(enabled: bool, exe_path: &str) -> Result<(), String> {
    let key = open_run_key(KEY_SET_VALUE)?;
    let name = wide(VALUE_NAME);
    if enabled {
        let command = autostart_command(exe_path);
        let data: Vec<u16> = command.encode_utf16().chain(std::iter::once(0)).collect();
        let bytes: Vec<u8> = data.iter().flat_map(|u| u.to_le_bytes()).collect();
        let rc = unsafe {
            RegSetValueExW(
                key.0,
                name.as_ptr(),
                0,
                REG_SZ,
                bytes.as_ptr(),
                bytes.len() as u32,
            )
        };
        if rc != ERROR_SUCCESS {
            return Err(format!("cannot set autostart value (Win32 error {})", rc));
        }
        Ok(())
    } else {
        let rc = unsafe { RegDeleteValueW(key.0, name.as_ptr()) };
        if rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND {
            Ok(())
        } else {
            Err(format!("cannot remove autostart value (Win32 error {})", rc))
        }
    }
}

/// Applies `enabled` for the currently running executable.
pub fn apply(enabled: bool) -> Result<(), String> {
    let exe = std::env::current_exe()
        .map_err(|e| format!("cannot determine current executable path: {}", e))?;
    let exe = exe.to_string_lossy().to_string();
    set_autostart(enabled, &exe)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn autostart_command_quotes_exe_and_adds_tray_flag() {
        assert_eq!(
            autostart_command(r"C:\Program Files\Silent Write\swc.exe"),
            "\"C:\\Program Files\\Silent Write\\swc.exe\" --tray"
        );
        assert_eq!(autostart_command(r"C:\swc.exe"), "\"C:\\swc.exe\" --tray");
        assert!(RUN_KEY.ends_with("CurrentVersion\\Run"));
        assert_eq!(VALUE_NAME, "SilentWriteChecker");
    }

    #[test]
    fn decode_reg_sz_reads_utf16le_until_nul() {
        let text = "\"C:\\x\\swc.exe\" --tray";
        let mut bytes: Vec<u8> = text.encode_utf16().flat_map(|u| u.to_le_bytes()).collect();
        bytes.extend_from_slice(&[0, 0, 0x41, 0x00]); // trailing data after NUL must be ignored
        assert_eq!(decode_reg_sz(&bytes).as_deref(), Some(text));
        assert_eq!(decode_reg_sz(&[0, 0]), None);
        assert_eq!(decode_reg_sz(&[1]), None);
        assert_eq!(decode_reg_sz(&[]), None);
    }
}
