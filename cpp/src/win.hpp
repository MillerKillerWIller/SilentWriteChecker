// Win32 wrapper: device handles, ioctl, processes, token elevation, system info.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <winioctl.h>
#include <ntddscsi.h>
#include <tlhelp32.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace swc::win {

class OwnedHandle {
public:
    OwnedHandle() = default;
    explicit OwnedHandle(HANDLE h) : h_(h) {}
    ~OwnedHandle();
    OwnedHandle(const OwnedHandle&) = delete;
    OwnedHandle& operator=(const OwnedHandle&) = delete;
    OwnedHandle(OwnedHandle&& other) noexcept;
    OwnedHandle& operator=(OwnedHandle&& other) noexcept;

    bool valid() const { return h_ != INVALID_HANDLE_VALUE && h_ != nullptr; }
    HANDLE get() const { return h_; }
    void reset();

private:
    HANDLE h_ = INVALID_HANDLE_VALUE;
};

// ATA_PASS_THROUGH_EX as defined in ntddscsi.h (x64 layout: 48 bytes).
struct AtaPassThroughEx {
    uint16_t length;
    uint16_t ata_flags;
    uint8_t path_id;
    uint8_t target_id;
    uint8_t lun;
    uint8_t reserved_as_uchar;
    uint32_t data_transfer_length;
    uint32_t timeout_value;
    uint32_t reserved_as_ulong;
    uint32_t padding;
    uintptr_t data_buffer_offset;
    uint8_t previous_task_file[8];
    uint8_t current_task_file[8];
};
static_assert(sizeof(AtaPassThroughEx) == 48, "ATA_PASS_THROUGH_EX must be 48 bytes on x64");

struct ProcessEntry {
    uint32_t pid = 0;
    std::string name;
};

std::optional<OwnedHandle> open_device(const std::wstring& path, DWORD access, DWORD share, DWORD& err);
bool ioctl(HANDLE handle, DWORD code, const void* in, DWORD in_size, void* out, DWORD out_size, DWORD& returned,
           DWORD& err);
bool disk_free_space(const std::wstring& dir, uint64_t& free_available, uint64_t& total, uint64_t& total_free,
                     DWORD& err);
std::optional<IO_COUNTERS> process_io_counters(uint32_t pid);
// Process creation time as a Windows FILETIME value (100 ns ticks since 1601).
std::optional<uint64_t> process_creation_filetime(uint32_t pid);
// Full image path of a process (e.g. C:\...\brave.exe), if accessible.
std::optional<std::string> process_exe_path(uint32_t pid);
std::vector<ProcessEntry> list_processes();

std::string utf16_to_utf8(const wchar_t* buf, size_t max_len);
std::wstring utf8_to_wide(const std::string& s);

bool is_elevated();
std::string computer_name();
std::string user_name();
std::string os_version_string();
uint32_t logical_drive_mask();
uint32_t current_process_id();

const char* win32_error_name(DWORD code);
std::string format_win32_error(DWORD code);
bool is_unsupported_error(DWORD code);

} // namespace swc::win
