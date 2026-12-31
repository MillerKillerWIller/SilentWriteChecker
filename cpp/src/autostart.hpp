// Opt-in autostart via HKCU\Software\Microsoft\Windows\CurrentVersion\Run.
// The registry value "SilentWriteChecker" points to `"<exe>" --tray`.
// Per-user only: never needs administrator rights.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace swc::autostart {

extern const wchar_t* const RUN_KEY;    // L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
extern const wchar_t* const VALUE_NAME; // L"SilentWriteChecker"

// Command line stored in the Run value: quoted executable plus --tray.
std::string autostart_command(const std::string& exe_path);

// Decodes a REG_SZ / REG_EXPAND_SZ byte buffer (UTF-16LE, NUL-terminated).
std::optional<std::string> decode_reg_sz(const std::vector<uint8_t>& bytes);

// Adds or removes the Run entry. Removing a missing value is not an error.
bool set_autostart(bool enabled, const std::string& exe_path, std::string& err);

// Applies enabled for the currently running executable.
bool apply(bool enabled, std::string& err);

} // namespace swc::autostart