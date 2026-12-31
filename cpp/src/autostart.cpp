#include "autostart.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cstdio>

namespace swc::autostart {

const wchar_t* const RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* const VALUE_NAME = L"SilentWriteChecker";

namespace {

constexpr DWORD kErrorFileNotFound = 2;

std::wstring wide(const std::string& s) {
    std::wstring out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<wchar_t>(c));
    }
    return out;
}

// Opens HKCU\<RUN_KEY>; caller owns the returned key and must RegCloseKey it.
HKEY open_run_key(DWORD sam, std::string& err) {
    HKEY hkey = nullptr;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, sam, &hkey);
    if (rc != ERROR_SUCCESS) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "cannot open HKCU\\%ls (Win32 error %ld)", RUN_KEY, rc);
        err = buf;
        return nullptr;
    }
    return hkey;
}

} // namespace

std::string autostart_command(const std::string& exe_path) {
    return "\"" + exe_path + "\" --tray";
}

std::optional<std::string> decode_reg_sz(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < 2 || bytes.size() % 2 != 0) {
        return std::nullopt;
    }
    std::u16string units;
    for (size_t i = 0; i + 1 < bytes.size(); i += 2) {
        uint16_t u = static_cast<uint16_t>(static_cast<uint16_t>(bytes[i]) |
                                           static_cast<uint16_t>(static_cast<uint16_t>(bytes[i + 1]) << 8));
        if (u == 0) {
            break;
        }
        units.push_back(static_cast<char16_t>(u));
    }
    if (units.empty()) {
        return std::nullopt;
    }
    // UTF-16LE -> UTF-8 (lossy for unpaired surrogates, matching from_utf16_lossy).
    std::wstring w;
    w.reserve(units.size());
    for (char16_t c : units) {
        w.push_back(static_cast<wchar_t>(c));
    }
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return std::nullopt;
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

bool set_autostart(bool enabled, const std::string& exe_path, std::string& err) {
    HKEY key = open_run_key(KEY_SET_VALUE, err);
    if (key == nullptr) {
        return false;
    }
    std::wstring name = VALUE_NAME;
    bool ok = false;
    if (enabled) {
        std::string command = autostart_command(exe_path);
        // Build UTF-16LE bytes of the command; paths may contain non-ASCII,
        // so convert via MultiByteToWideChar on the UTF-8 string.
        std::wstring wcmd;
        {
            int n = MultiByteToWideChar(CP_UTF8, 0, command.c_str(), static_cast<int>(command.size()), nullptr, 0);
            wcmd.assign(static_cast<size_t>(n > 0 ? n : 0), L'\0');
            if (n > 0) {
                MultiByteToWideChar(CP_UTF8, 0, command.c_str(), static_cast<int>(command.size()), wcmd.data(), n);
            }
        }
        std::vector<uint8_t> bytes;
        bytes.reserve((wcmd.size() + 1) * sizeof(wchar_t));
        for (wchar_t c : wcmd) {
            bytes.push_back(static_cast<uint8_t>(c & 0xFF));
            bytes.push_back(static_cast<uint8_t>((c >> 8) & 0xFF));
        }
        bytes.push_back(0);
        bytes.push_back(0);
        LONG rc = RegSetValueExW(key, name.c_str(), 0, REG_SZ, bytes.data(), static_cast<DWORD>(bytes.size()));
        if (rc != ERROR_SUCCESS) {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "cannot set autostart value (Win32 error %ld)", rc);
            err = buf;
        } else {
            ok = true;
        }
    } else {
        LONG rc = RegDeleteValueW(key, name.c_str());
        if (rc == ERROR_SUCCESS || rc == kErrorFileNotFound) {
            ok = true;
        } else {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "cannot remove autostart value (Win32 error %ld)", rc);
            err = buf;
        }
    }
    RegCloseKey(key);
    return ok;
}

bool apply(bool enabled, std::string& err) {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
    if (n == 0 || n >= sizeof(buf) / sizeof(buf[0])) {
        err = "cannot determine current executable path";
        return false;
    }
    // Convert the wide path to UTF-8 (set_autostart takes UTF-8 like Rust).
    int needed = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        err = "cannot determine current executable path";
        return false;
    }
    std::string exe(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(n), exe.data(), needed, nullptr, nullptr);
    return set_autostart(enabled, exe, err);
}

} // namespace swc::autostart