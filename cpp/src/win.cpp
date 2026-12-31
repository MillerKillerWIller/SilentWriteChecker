#include "win.hpp"

#include <cstdio>
#include <cstring>

namespace swc::win {

OwnedHandle::~OwnedHandle() { reset(); }

OwnedHandle::OwnedHandle(OwnedHandle&& other) noexcept : h_(other.h_) { other.h_ = INVALID_HANDLE_VALUE; }

OwnedHandle& OwnedHandle::operator=(OwnedHandle&& other) noexcept {
    if (this != &other) {
        reset();
        h_ = other.h_;
        other.h_ = INVALID_HANDLE_VALUE;
    }
    return *this;
}

void OwnedHandle::reset() {
    if (valid()) {
        CloseHandle(h_);
    }
    h_ = INVALID_HANDLE_VALUE;
}

std::optional<OwnedHandle> open_device(const std::wstring& path, DWORD access, DWORD share, DWORD& err) {
    HANDLE h = CreateFileW(path.c_str(), access, share, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = GetLastError();
        return std::nullopt;
    }
    return OwnedHandle(h);
}

bool ioctl(HANDLE handle, DWORD code, const void* in, DWORD in_size, void* out, DWORD out_size, DWORD& returned,
           DWORD& err) {
    returned = 0;
    BOOL ok = DeviceIoControl(handle, code, const_cast<void*>(in), in_size, out, out_size, &returned, nullptr);
    if (!ok) {
        err = GetLastError();
        return false;
    }
    return true;
}

bool disk_free_space(const std::wstring& dir, uint64_t& free_available, uint64_t& total, uint64_t& total_free,
                     DWORD& err) {
    ULARGE_INTEGER avail{};
    ULARGE_INTEGER tot{};
    ULARGE_INTEGER tot_free{};
    if (!GetDiskFreeSpaceExW(dir.c_str(), &avail, &tot, &tot_free)) {
        err = GetLastError();
        return false;
    }
    free_available = avail.QuadPart;
    total = tot.QuadPart;
    total_free = tot_free.QuadPart;
    return true;
}

std::optional<IO_COUNTERS> process_io_counters(uint32_t pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) {
        return std::nullopt;
    }
    IO_COUNTERS counters{};
    BOOL ok = GetProcessIoCounters(h, &counters);
    CloseHandle(h);
    if (!ok) {
        return std::nullopt;
    }
    return counters;
}

std::optional<uint64_t> process_creation_filetime(uint32_t pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) {
        return std::nullopt;
    }
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    BOOL ok = GetProcessTimes(h, &creation, &exit, &kernel, &user);
    CloseHandle(h);
    if (!ok) {
        return std::nullopt;
    }
    ULARGE_INTEGER value;
    value.LowPart = creation.dwLowDateTime;
    value.HighPart = creation.dwHighDateTime;
    return static_cast<uint64_t>(value.QuadPart);
}

std::optional<std::string> process_exe_path(uint32_t pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h == nullptr) {
        return std::nullopt;
    }
    wchar_t buf[1024];
    DWORD size = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
    BOOL ok = QueryFullProcessImageNameW(h, 0, buf, &size);
    CloseHandle(h);
    if (!ok || size == 0) {
        return std::nullopt;
    }
    return utf16_to_utf8(buf, size);
}

std::vector<ProcessEntry> list_processes() {
    std::vector<ProcessEntry> result;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE || snap == nullptr) {
        return result;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    BOOL ok = Process32FirstW(snap, &entry);
    while (ok) {
        ProcessEntry pe;
        pe.pid = entry.th32ProcessID;
        pe.name = utf16_to_utf8(entry.szExeFile, 260);
        result.push_back(std::move(pe));
        entry.dwSize = sizeof(entry);
        ok = Process32NextW(snap, &entry);
    }
    CloseHandle(snap);
    return result;
}

std::string utf16_to_utf8(const wchar_t* buf, size_t max_len) {
    size_t len = 0;
    while (len < max_len && buf[len] != L'\0') {
        ++len;
    }
    if (len == 0) {
        return {};
    }
    int needed = WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, buf, static_cast<int>(len), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

bool is_elevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elevation{};
    DWORD ret_len = 0;
    BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &ret_len);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

std::string computer_name() {
    wchar_t buf[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
    if (!GetComputerNameW(buf, &size)) {
        return "unknown";
    }
    return utf16_to_utf8(buf, size);
}

std::string user_name() {
    wchar_t buf[256];
    DWORD size = static_cast<DWORD>(sizeof(buf) / sizeof(buf[0]));
    if (!GetUserNameW(buf, &size)) {
        return "unknown";
    }
    size_t len = size > 0 ? static_cast<size_t>(size - 1) : 0;
    if (len > 255) {
        len = 255;
    }
    return utf16_to_utf8(buf, len);
}

namespace {

struct OsVersionInfoW {
    DWORD dwOSVersionInfoSize;
    DWORD dwMajorVersion;
    DWORD dwMinorVersion;
    DWORD dwBuildNumber;
    DWORD dwPlatformId;
    wchar_t szCSDVersion[128];
};

using RtlGetVersionFn = LONG(WINAPI*)(OsVersionInfoW*);

} // namespace

std::string os_version_string() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll != nullptr) {
        auto fn = reinterpret_cast<RtlGetVersionFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
        if (fn != nullptr) {
            OsVersionInfoW info{};
            info.dwOSVersionInfoSize = sizeof(info);
            if (fn(&info) == 0) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "Windows %lu.%lu.%lu",
                              static_cast<unsigned long>(info.dwMajorVersion),
                              static_cast<unsigned long>(info.dwMinorVersion),
                              static_cast<unsigned long>(info.dwBuildNumber));
                return buf;
            }
        }
    }
    return "Windows (unknown version)";
}

uint32_t logical_drive_mask() { return GetLogicalDrives(); }

uint32_t current_process_id() { return GetCurrentProcessId(); }

const char* win32_error_name(DWORD code) {
    switch (code) {
    case 1:
        return "ERROR_INVALID_FUNCTION";
    case 2:
        return "ERROR_FILE_NOT_FOUND";
    case 5:
        return "ERROR_ACCESS_DENIED";
    case 32:
        return "ERROR_SHARING_VIOLATION";
    case 50:
        return "ERROR_NOT_SUPPORTED";
    case 87:
        return "ERROR_INVALID_PARAMETER";
    case 122:
        return "ERROR_INSUFFICIENT_BUFFER";
    case 1117:
        return "ERROR_IO_DEVICE";
    default:
        return "WIN32_ERROR";
    }
}

std::string format_win32_error(DWORD code) {
    return std::string(win32_error_name(code)) + " (" + std::to_string(code) + ")";
}

bool is_unsupported_error(DWORD code) { return code == 1 || code == 50 || code == 87 || code == 1117; }

} // namespace swc::win
