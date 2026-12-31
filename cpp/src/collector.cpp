#include "collector.hpp"

#include "alerts.hpp"
#include "util.hpp"
#include "wear.hpp"
#include "win.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>

namespace swc::collector {

namespace {

uint16_t le16(const uint8_t* b, size_t o) {
    return static_cast<uint16_t>(static_cast<uint16_t>(b[o]) | (static_cast<uint16_t>(b[o + 1]) << 8));
}

uint32_t le32(const uint8_t* b, size_t o) {
    return static_cast<uint32_t>(b[o]) | (static_cast<uint32_t>(b[o + 1]) << 8) |
           (static_cast<uint32_t>(b[o + 2]) << 16) | (static_cast<uint32_t>(b[o + 3]) << 24);
}

uint64_t le64(const uint8_t* b, size_t o) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) {
        v = (v << 8) | static_cast<uint64_t>(b[o + static_cast<size_t>(i)]);
    }
    return v;
}

uint64_t le48(const uint8_t* b) {
    uint64_t v = 0;
    for (int i = 5; i >= 0; --i) {
        v = (v << 8) | static_cast<uint64_t>(b[i]);
    }
    return v;
}

void put_u32(std::vector<uint8_t>& b, size_t o, uint32_t v) {
    b[o] = static_cast<uint8_t>(v & 0xFF);
    b[o + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    b[o + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    b[o + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

uint64_t sat_add(uint64_t a, uint64_t b) {
    return (std::numeric_limits<uint64_t>::max() - a < b) ? std::numeric_limits<uint64_t>::max() : a + b;
}

uint64_t sat_sub(uint64_t a, uint64_t b) { return a > b ? a - b : 0; }

// --- SMART queries on device handles ---------------------------------------

bool query_nvme_smart_log(HANDLE handle, SmartLog& log, DWORD& err) {
    // Single in/out buffer: STORAGE_PROPERTY_QUERY header (8 bytes, with
    // AdditionalParameters) + STORAGE_PROTOCOL_SPECIFIC_DATA (40 bytes) + 512 data.
    constexpr size_t HEADER = 8;
    constexpr size_t SPEC = 40;
    constexpr size_t DATA_OFF = HEADER + SPEC;
    std::vector<uint8_t> buf(DATA_OFF + 512, 0);
    put_u32(buf, 0, 49);  // StorageDeviceProtocolSpecificProperty
    put_u32(buf, 4, 0);   // PropertyStandardQuery
    put_u32(buf, HEADER + 0, 3);   // ProtocolTypeNvme
    put_u32(buf, HEADER + 4, 2);   // NVMeDataTypeLogPage
    put_u32(buf, HEADER + 8, 0x02); // NVMe SMART / Health Information log page
    put_u32(buf, HEADER + 12, 0);   // sub value
    put_u32(buf, HEADER + 16, static_cast<uint32_t>(SPEC)); // ProtocolDataOffset
    put_u32(buf, HEADER + 20, 512);                         // ProtocolDataLength
    DWORD returned = 0;
    if (!win::ioctl(handle, IOCTL_STORAGE_QUERY_PROPERTY, buf.data(), static_cast<DWORD>(buf.size()), buf.data(),
                    static_cast<DWORD>(buf.size()), returned, err)) {
        return false;
    }
    if (static_cast<size_t>(returned) < DATA_OFF) {
        err = ERROR_INVALID_PARAMETER;
        return false;
    }
    size_t reply_off = le32(buf.data(), HEADER + 16);
    size_t reply_len = le32(buf.data(), HEADER + 20);
    if (reply_off < SPEC || reply_len < 512) {
        err = ERROR_INVALID_PARAMETER;
        return false;
    }
    size_t start = HEADER + reply_off;
    if (start + 512 > buf.size()) {
        err = ERROR_INVALID_PARAMETER;
        return false;
    }
    std::memcpy(log.data(), buf.data() + start, 512);
    return true;
}

bool query_ata_smart_log(uint32_t index, SmartLog& log, DWORD& err) {
    std::wstring path = L"\\\\.\\PhysicalDrive" + std::to_wstring(index);
    // ATA pass-through requires read/write access to the device (admin only).
    auto handle = win::open_device(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, err);
    if (!handle.has_value()) {
        return false;
    }
    constexpr size_t HDR_SIZE = sizeof(win::AtaPassThroughEx);
    static_assert(sizeof(win::AtaPassThroughEx) == 48, "header size");
    std::vector<uint8_t> buf(HDR_SIZE + 512, 0);
    win::AtaPassThroughEx hdr{};
    hdr.length = static_cast<uint16_t>(HDR_SIZE);
    hdr.ata_flags = ATA_FLAGS_DRDY_REQUIRED | ATA_FLAGS_DATA_IN;
    hdr.data_transfer_length = 512;
    hdr.timeout_value = 5;
    hdr.data_buffer_offset = HDR_SIZE;
    // SMART READ DATA: Features=D0, SectorCount=1, LBA low=1, CylLow=C2, CylHigh=4F, DriveHead=A0, Command=B0
    const uint8_t task_file[8] = {0xD0, 0x01, 0x01, 0xC2, 0x4F, 0xA0, 0xB0, 0x00};
    std::memcpy(hdr.current_task_file, task_file, sizeof(task_file));
    std::memcpy(buf.data(), &hdr, HDR_SIZE);
    DWORD returned = 0;
    if (!win::ioctl(handle->get(), IOCTL_ATA_PASS_THROUGH, buf.data(), static_cast<DWORD>(buf.size()), buf.data(),
                    static_cast<DWORD>(buf.size()), returned, err)) {
        return false;
    }
    std::memcpy(log.data(), buf.data() + HDR_SIZE, 512);
    return true;
}

SmartInfo collect_smart(HANDLE handle, uint32_t disk_index, uint32_t bus_type) {
    if (bus_type == 17) {
        SmartLog log{};
        DWORD err = 0;
        if (query_nvme_smart_log(handle, log, err)) {
            return parse_nvme_smart_log(log);
        }
        return smart_error("nvme", static_cast<uint32_t>(err));
    }
    if (bus_type == 11 || bus_type == 3 || bus_type == 10) {
        SmartLog log{};
        DWORD err = 0;
        if (query_ata_smart_log(disk_index, log, err)) {
            SmartInfo info;
            std::string perr;
            if (parse_ata_smart_log(log, info, perr)) {
                return info;
            }
            return SmartInfo::unavailable("ata", "error", perr);
        }
        return smart_error("ata", static_cast<uint32_t>(err));
    }
    return SmartInfo::unavailable(
        "unavailable", "unsupported",
        "SMART collection is not supported for bus type " + std::to_string(bus_type) + " (" +
            bus_type_name(bus_type) + ")");
}

// --- disk probing -----------------------------------------------------------

std::string sanitize_ascii(const uint8_t* data, size_t len) {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) {
        uint8_t c = data[i];
        out.push_back((c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?');
    }
    size_t begin = out.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    size_t end = out.find_last_not_of(" \t\r\n");
    return out.substr(begin, end - begin + 1);
}

std::string cstr_at(const std::vector<uint8_t>& buf, uint32_t offset) {
    if (offset == 0 || static_cast<size_t>(offset) >= buf.size()) {
        return {};
    }
    size_t off = offset;
    size_t end = off;
    while (end < buf.size() && buf[end] != 0) {
        ++end;
    }
    return sanitize_ascii(buf.data() + off, end - off);
}

struct Descriptor {
    std::string vendor;
    std::string product;
    std::string firmware;
    std::string serial;
    uint32_t bus_type = 0;
};

bool query_device_descriptor(HANDLE handle, Descriptor& out_desc) {
    // STORAGE_PROPERTY_QUERY { PropertyId=0, QueryType=0, AdditionalParameters[1] }
    uint8_t query[12] = {};
    std::vector<uint8_t> out(1024, 0);
    DWORD returned = 0;
    DWORD err = 0;
    if (!win::ioctl(handle, IOCTL_STORAGE_QUERY_PROPERTY, query, 12, out.data(), static_cast<DWORD>(out.size()),
                    returned, err)) {
        return false;
    }
    if (returned < 36) {
        return false;
    }
    out_desc.vendor = cstr_at(out, le32(out.data(), 12));
    out_desc.product = cstr_at(out, le32(out.data(), 16));
    out_desc.firmware = cstr_at(out, le32(out.data(), 20));
    out_desc.serial = cstr_at(out, le32(out.data(), 24));
    out_desc.bus_type = le32(out.data(), 28);
    return true;
}

std::optional<bool> query_seek_penalty(HANDLE handle) {
    // STORAGE_PROPERTY_QUERY { PropertyId=7 (StorageDeviceSeekPenaltyProperty), QueryType=0 }
    uint8_t query[12] = {};
    query[0] = 7;
    uint8_t out[16] = {};
    DWORD returned = 0;
    DWORD err = 0;
    if (!win::ioctl(handle, IOCTL_STORAGE_QUERY_PROPERTY, query, 12, out, 16, returned, err)) {
        return std::nullopt;
    }
    if (returned < 9) {
        return std::nullopt;
    }
    return out[8] != 0; // IncursSeekPenalty (BOOLEAN)
}

std::optional<uint64_t> query_disk_size(HANDLE handle) {
    // IOCTL_DISK_GET_DRIVE_GEOMETRY_EX: DISK_GEOMETRY (24 bytes), DiskSize i64 @24.
    uint8_t out[256] = {};
    DWORD returned = 0;
    DWORD err = 0;
    if (!win::ioctl(handle, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, out, sizeof(out), returned, err)) {
        return std::nullopt;
    }
    if (returned < 32) {
        return std::nullopt;
    }
    uint64_t raw = le64(out, 24);
    int64_t size = static_cast<int64_t>(raw);
    if (size > 0) {
        return static_cast<uint64_t>(size);
    }
    return std::nullopt;
}

Telemetry collect_telemetry(HANDLE handle) {
    // DISK_PERFORMANCE (x64, 88 bytes): BytesRead i64 @0, BytesWritten i64 @8,
    // ReadCount u32 @40, WriteCount u32 @44.
    Telemetry t;
    uint8_t out[128] = {};
    DWORD returned = 0;
    DWORD err = 0;
    if (win::ioctl(handle, IOCTL_DISK_PERFORMANCE, nullptr, 0, out, sizeof(out), returned, err)) {
        if (returned >= 56) {
            constexpr uint64_t MAX_I64 = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
            t.status = "ok";
            t.bytes_read_total = std::min(le64(out, 0), MAX_I64);
            t.bytes_written_total = std::min(le64(out, 8), MAX_I64);
            t.read_count = le32(out, 40);
            t.write_count = le32(out, 44);
            return t;
        }
        t.status = "unavailable";
        t.error = "IOCTL_DISK_PERFORMANCE returned a short buffer";
        return t;
    }
    t.status = "unavailable";
    t.error = "IOCTL_DISK_PERFORMANCE failed (" + win::format_win32_error(err) + ")";
    return t;
}

DiskSample probe_disk(uint32_t index, HANDLE handle) {
    Descriptor desc;
    bool have_desc = query_device_descriptor(handle, desc);
    if (!have_desc) {
        desc = Descriptor{};
        desc.product = "Unknown";
    }
    std::string model;
    if (desc.vendor.empty()) {
        model = desc.product.empty() ? "Unknown" : desc.product;
    } else {
        model = desc.vendor + " " + desc.product;
    }
    std::optional<bool> seek = query_seek_penalty(handle);
    std::optional<bool> is_ssd;
    if (seek.has_value()) {
        is_ssd = !*seek;
    } else if (desc.bus_type == 17) {
        is_ssd = true;
    }

    DiskSample disk;
    disk.index = index;
    disk.model = model;
    disk.serial = desc.serial;
    disk.firmware = desc.firmware;
    disk.bus_type = bus_type_name(desc.bus_type);
    disk.is_ssd = is_ssd;
    disk.size_bytes = query_disk_size(handle);
    disk.smart = collect_smart(handle, index, desc.bus_type);
    disk.telemetry = collect_telemetry(handle);
    disk.wear = wear::not_evaluated(0);
    return disk;
}

std::vector<DiskSample> collect_disks() {
    std::vector<DiskSample> disks;
    for (uint32_t index = 0; index < 64; ++index) {
        DWORD err = 0;
        auto handle = win::open_device(L"\\\\.\\PhysicalDrive" + std::to_wstring(index), 0,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE, err);
        if (!handle.has_value()) {
            continue;
        }
        disks.push_back(probe_disk(index, handle->get()));
    }
    return disks;
}

// --- volumes & processes ----------------------------------------------------

std::vector<VolumeInfo> collect_volumes() {
    uint32_t mask = win::logical_drive_mask();
    std::vector<VolumeInfo> out;
    for (uint32_t i = 0; i < 26; ++i) {
        if ((mask & (1u << i)) == 0) {
            continue;
        }
        char letter = static_cast<char>('A' + i);
        std::string mount;
        mount.push_back(letter);
        mount += ":\\";
        uint64_t free_avail = 0, total = 0, total_free = 0;
        DWORD err = 0;
        if (!win::disk_free_space(win::utf8_to_wide(mount), free_avail, total, total_free, err)) {
            continue;
        }
        std::optional<uint32_t> disk_index;
        uint32_t extents_count = 0;
        std::wstring dev = L"\\\\.\\";
        dev.push_back(static_cast<wchar_t>(letter));
        dev.push_back(L':');
        DWORD oerr = 0;
        auto h = win::open_device(dev, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, oerr);
        if (h.has_value()) {
            uint8_t buf[1024] = {};
            DWORD ret = 0;
            DWORD ierr = 0;
            if (win::ioctl(h->get(), IOCTL_VOLUME_GET_VOLUME_DISK_EXTENTS, nullptr, 0, buf, sizeof(buf), ret, ierr)) {
                if (ret >= 8) {
                    extents_count = le32(buf, 0);
                    if (extents_count > 0 && ret >= 16) {
                        disk_index = le32(buf, 8);
                    }
                }
            }
        }
        uint64_t used = sat_sub(total, total_free);
        VolumeInfo v;
        v.mount = mount;
        v.disk_index = disk_index;
        v.extents_count = extents_count;
        v.size_bytes = total;
        v.free_bytes = free_avail;
        v.used_percent = total > 0 ? static_cast<double>(used) * 100.0 / static_cast<double>(total) : 0.0;
        out.push_back(std::move(v));
    }
    return out;
}

struct RawProc {
    uint32_t pid = 0;
    std::string name;
    uint64_t read = 0;
    uint64_t write = 0;
};

std::pair<std::vector<RawProc>, uint32_t> collect_processes_raw() {
    std::vector<RawProc> raws;
    uint32_t inaccessible = 0;
    for (const auto& pe : win::list_processes()) {
        if (pe.pid == 0) {
            ++inaccessible;
            continue;
        }
        auto counters = win::process_io_counters(pe.pid);
        if (counters.has_value()) {
            RawProc rp;
            rp.pid = pe.pid;
            rp.name = pe.name;
            rp.read = counters->ReadTransferCount;
            rp.write = counters->WriteTransferCount;
            raws.push_back(std::move(rp));
        } else {
            ++inaccessible;
        }
    }
    return {std::move(raws), inaccessible};
}

} // namespace

// --- SMART parsing ----------------------------------------------------------

SmartInfo parse_nvme_smart_log(const SmartLog& log) {
    SmartInfo s;
    s.source = "nvme";
    s.status = "ok";
    uint16_t temp_k = le16(log.data(), 1);
    if (temp_k != 0 && temp_k != 0xFFFF) {
        s.temperature_c = static_cast<double>(temp_k) - 273.15;
    }
    uint64_t data_units_written = le64(log.data(), 48);
    s.percentage_used = static_cast<double>(log[5]);
    s.data_units_written = data_units_written;
    constexpr uint64_t UNIT = 512000;
    s.lifetime_writes_bytes =
        data_units_written > std::numeric_limits<uint64_t>::max() / UNIT
            ? std::numeric_limits<uint64_t>::max()
            : data_units_written * UNIT;
    // Every NVMe SMART counter is 16 bytes wide (128-bit LE); we use the low 64 bits.
    s.power_cycles = le64(log.data(), 112);
    s.power_on_hours = le64(log.data(), 128);
    s.unsafe_shutdowns = le64(log.data(), 144);
    s.media_errors = le64(log.data(), 160);
    s.critical_warning = static_cast<uint32_t>(log[0]);
    return s;
}

std::string ata_attr_name(uint32_t id) {
    switch (id) {
    case 5:
        return "Reallocated_Sector_Ct";
    case 9:
        return "Power_On_Hours";
    case 12:
        return "Power_Cycle_Count";
    case 177:
        return "Wear_Leveling_Count";
    case 194:
        return "Temperature_Celsius";
    case 197:
        return "Current_Pending_Sector";
    case 198:
        return "Offline_Uncorrectable";
    case 231:
        return "SSD_Life_Left";
    case 241:
        return "Total_LBAs_Written";
    case 242:
        return "Total_LBAs_Read";
    default:
        return "Attr_" + std::to_string(id);
    }
}

bool parse_ata_smart_log(const SmartLog& log, SmartInfo& out, std::string& err) {
    std::vector<AtaAttr> attrs;
    for (size_t i = 0; i < 30; ++i) {
        size_t o = 2 + i * 12;
        uint32_t id = log[o];
        if (id == 0) {
            continue;
        }
        AtaAttr a;
        a.id = id;
        a.name = ata_attr_name(id);
        a.value = log[o + 3];
        a.worst = log[o + 4];
        a.raw = le48(log.data() + o + 5);
        attrs.push_back(std::move(a));
    }
    if (attrs.empty()) {
        err = "ATA SMART data contains no attributes";
        return false;
    }
    auto raw_of = [&attrs](uint32_t id) -> std::optional<uint64_t> {
        for (const auto& a : attrs) {
            if (a.id == id) {
                return a.raw;
            }
        }
        return std::nullopt;
    };
    SmartInfo s;
    s.source = "ata";
    s.status = "ok";
    if (auto raw = raw_of(241); raw.has_value() && *raw <= std::numeric_limits<uint64_t>::max() / 512) {
        s.lifetime_writes_bytes = *raw * 512;
    }
    if (auto raw = raw_of(231); raw.has_value() && *raw <= 100) {
        s.percentage_used = 100.0 - static_cast<double>(*raw);
    }
    if (auto raw = raw_of(194); raw.has_value()) {
        double t = static_cast<double>(*raw & 0xFF);
        if (t >= 1.0 && t <= 125.0) {
            s.temperature_c = t;
        }
    }
    s.power_on_hours = raw_of(9);
    s.power_cycles = raw_of(12);
    // ATA SMART READ DATA: byte 511 is the 8-bit two's complement of the sum
    // of bytes 0..=510, so a valid log sums to 0 modulo 256. A bad checksum is
    // reported but never discards otherwise parseable attributes.
    uint32_t checksum_sum = 0;
    for (uint8_t b : log) {
        checksum_sum += b;
    }
    s.checksum_valid = ((checksum_sum % 256u) == 0u);
    s.attrs = std::move(attrs);
    out = std::move(s);
    return true;
}

std::string bus_type_name(uint32_t bus) {
    switch (bus) {
    case 1:
        return "SCSI";
    case 2:
        return "ATAPI";
    case 3:
        return "ATA";
    case 4:
        return "1394";
    case 5:
        return "SSA";
    case 6:
        return "Fibre";
    case 7:
        return "USB";
    case 8:
        return "RAID";
    case 9:
        return "iSCSI";
    case 10:
        return "SAS";
    case 11:
        return "SATA";
    case 12:
        return "SD";
    case 13:
        return "MMC";
    case 14:
        return "Virtual";
    case 15:
        return "FileBackedVirtual";
    case 16:
        return "Spaces";
    case 17:
        return "NVMe";
    case 18:
        return "SCM";
    case 19:
        return "UFS";
    default:
        return "Unknown(" + std::to_string(bus) + ")";
    }
}

SmartInfo smart_error(const std::string& source, uint32_t code) {
    std::string err = win::format_win32_error(code);
    if (code == ERROR_ACCESS_DENIED) {
        std::string msg = source == "ata"
                              ? "Administrator privileges are required for ATA SMART pass-through (" + err + ")"
                              : "Access denied while reading SMART data (" + err + ")";
        return SmartInfo::unavailable(source, "privilege_required", msg);
    }
    if (win::is_unsupported_error(code)) {
        std::string upper = source;
        for (auto& c : upper) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        return SmartInfo::unavailable(source, "unsupported",
                                      upper + " SMART is not supported by this device/controller (" + err + ")");
    }
    return SmartInfo::unavailable(source, "error", "SMART query failed (" + err + ")");
}

// --- session & sampling -----------------------------------------------------

Session::Session()
    : started_instant(std::chrono::steady_clock::now()), last_instant(started_instant), has_last(false),
      started_unix(util::now_unix()) {}

SampleReport take_sample(Session& session, const Config& cfg) {
    using clock = std::chrono::steady_clock;
    clock::time_point now = clock::now();
    double generated_unix = util::now_unix();
    double interval_secs = 0.0;
    if (session.has_last) {
        interval_secs = std::chrono::duration<double>(now - session.last_instant).count();
    }
    session.sample_index += 1;
    uint32_t sample_index = session.sample_index;

    // --- disks ---
    std::vector<DiskSample> disks = collect_disks();
    uint64_t interval_written = 0;
    uint64_t interval_read = 0;
    for (auto& disk : disks) {
        auto it = session.prev_disks.find(disk.index);
        bool had_prev = it != session.prev_disks.end();
        uint64_t prev_r = had_prev ? it->second.first : disk.telemetry.bytes_read_total;
        uint64_t prev_w = had_prev ? it->second.second : disk.telemetry.bytes_written_total;
        session.prev_disks[disk.index] = {disk.telemetry.bytes_read_total, disk.telemetry.bytes_written_total};
        if (disk.telemetry.status == "ok" && had_prev) {
            disk.telemetry.bytes_read_delta = sat_sub(disk.telemetry.bytes_read_total, prev_r);
            disk.telemetry.bytes_written_delta = sat_sub(disk.telemetry.bytes_written_total, prev_w);
        }
        disk.telemetry.elapsed_secs = interval_secs;
        if (interval_secs > 0.0) {
            disk.telemetry.read_bytes_per_sec =
                static_cast<double>(disk.telemetry.bytes_read_delta) / interval_secs;
            disk.telemetry.write_bytes_per_sec =
                static_cast<double>(disk.telemetry.bytes_written_delta) / interval_secs;
        }
        interval_written = sat_add(interval_written, disk.telemetry.bytes_written_delta);
        interval_read = sat_add(interval_read, disk.telemetry.bytes_read_delta);

        std::optional<double> observed;
        if (interval_secs > 0.0) {
            observed = disk.telemetry.write_bytes_per_sec;
        }
        WearInfo wear = wear::evaluate(disk.is_ssd, cfg.rated_tbw_bytes, disk.smart.lifetime_writes_bytes,
                                       disk.smart.percentage_used, disk.smart.power_on_hours, observed);
        disk.alerts = alerts::evaluate_disk(cfg, disk, wear);
        disk.wear = wear;
    }
    session.total_written = sat_add(session.total_written, interval_written);
    session.total_read = sat_add(session.total_read, interval_read);
    session.last_instant = now;
    session.has_last = true;

    // --- volumes ---
    std::vector<VolumeInfo> volumes = collect_volumes();

    // --- processes ---
    auto [raw_procs, processes_inaccessible] = collect_processes_raw();
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> new_prev;
    std::vector<ProcRow> rows;
    rows.reserve(raw_procs.size());
    for (const auto& p : raw_procs) {
        auto it = session.prev_procs.find(p.pid);
        bool had_prev = it != session.prev_procs.end();
        uint64_t prev_r = had_prev ? it->second.first : p.read;
        uint64_t prev_w = had_prev ? it->second.second : p.write;
        new_prev[p.pid] = {p.read, p.write};
        uint64_t dr = had_prev ? sat_sub(p.read, prev_r) : 0;
        uint64_t dw = had_prev ? sat_sub(p.write, prev_w) : 0;
        double rrate = 0.0;
        double wrate = 0.0;
        if (interval_secs > 0.0) {
            rrate = static_cast<double>(dr) / interval_secs;
            wrate = static_cast<double>(dw) / interval_secs;
        }
        ProcRow row;
        row.pid = p.pid;
        row.name = p.name;
        row.read_bytes_total = p.read;
        row.write_bytes_total = p.write;
        row.bytes_read_delta = dr;
        row.bytes_written_delta = dw;
        row.read_bytes_per_sec = rrate;
        row.write_bytes_per_sec = wrate;
        rows.push_back(std::move(row));
    }
    session.prev_procs = std::move(new_prev);

    // --- session-level alerts (evaluated on the full, untruncated list) ---
    std::vector<Alert> session_alerts = alerts::evaluate_session(cfg, session.total_written, rows, interval_secs);

    // --- alert history ---
    for (const auto& disk : disks) {
        for (const auto& a : disk.alerts) {
            session.alert_history.push_back(AlertRecord{sample_index, a.severity, a.code, a.message});
        }
    }
    for (const auto& a : session_alerts) {
        session.alert_history.push_back(AlertRecord{sample_index, a.severity, a.code, a.message});
    }
    while (session.alert_history.size() > 200) {
        session.alert_history.erase(session.alert_history.begin());
    }

    // --- top processes for the report ---
    std::sort(rows.begin(), rows.end(), [](const ProcRow& a, const ProcRow& b) {
        if (a.bytes_written_delta != b.bytes_written_delta) {
            return a.bytes_written_delta > b.bytes_written_delta;
        }
        if (a.write_bytes_total != b.write_bytes_total) {
            return a.write_bytes_total > b.write_bytes_total;
        }
        if (a.write_bytes_per_sec != b.write_bytes_per_sec) {
            return a.write_bytes_per_sec > b.write_bytes_per_sec;
        }
        if (a.name != b.name) {
            return a.name < b.name;
        }
        return a.pid < b.pid;
    });
    if (rows.size() > cfg.max_processes) {
        rows.resize(static_cast<size_t>(cfg.max_processes));
    }

    double end_elapsed = std::chrono::duration<double>(clock::now() - session.started_instant).count();
    double avg_bps = end_elapsed > 0.0 ? static_cast<double>(session.total_written) / end_elapsed : 0.0;
    double last_bps = interval_secs > 0.0 ? static_cast<double>(interval_written) / interval_secs : 0.0;

    SampleReport report;
    report.implementation = IMPLEMENTATION;
    report.version = VERSION;
    report.session_started_unix = session.started_unix;
    report.timestamp_utc = util::format_utc(static_cast<uint64_t>(generated_unix));
    report.sample_index = sample_index;
    report.interval_secs = interval_secs;
    report.disks = std::move(disks);
    report.volumes = std::move(volumes);
    report.processes = std::move(rows);
    report.processes_inaccessible = processes_inaccessible;
    report.session_elapsed_secs = end_elapsed;
    report.session_total_written = session.total_written;
    report.session_total_read = session.total_read;
    report.session_avg_write_bps = avg_bps;
    report.session_last_interval_written = interval_written;
    report.session_last_interval_secs = interval_secs;
    report.session_last_interval_write_bps = last_bps;
    report.session_alerts = std::move(session_alerts);
    report.alert_history = session.alert_history;
    return report;
}

std::pair<std::vector<ProcessWrite>, uint32_t> process_write_snapshot() {
    auto [raws, inaccessible] = collect_processes_raw();
    std::vector<ProcessWrite> out;
    out.reserve(raws.size());
    for (const auto& r : raws) {
        ProcessWrite pw;
        pw.name = r.name;
        pw.write_bytes = r.write;
        pw.creation_filetime = win::process_creation_filetime(r.pid);
        pw.exe_path = win::process_exe_path(r.pid);
        out.push_back(std::move(pw));
    }
    return {std::move(out), inaccessible};
}

} // namespace swc::collector
