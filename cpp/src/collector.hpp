// Storage, SMART and write-telemetry collectors. NVMe SMART and disk telemetry
// work without admin; SATA SMART needs an elevated ATA pass-through.
#pragma once

#include "types.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace swc::collector {

using SmartLog = std::array<uint8_t, 512>;

std::string bus_type_name(uint32_t bus);
std::string ata_attr_name(uint32_t id);

// Pure parsers (unit-tested with synthetic 512-byte buffers).
SmartInfo parse_nvme_smart_log(const SmartLog& log);
bool parse_ata_smart_log(const SmartLog& log, SmartInfo& out, std::string& err);
SmartInfo smart_error(const std::string& source, uint32_t code);

struct Session {
    std::chrono::steady_clock::time_point started_instant;
    std::chrono::steady_clock::time_point last_instant;
    bool has_last = false;
    double started_unix = 0.0;
    uint32_t sample_index = 0;
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> prev_disks; // read, written totals
    std::map<uint32_t, std::pair<uint64_t, uint64_t>> prev_procs; // read, written totals
    uint64_t total_written = 0;
    uint64_t total_read = 0;
    std::vector<AlertRecord> alert_history;

    Session();
};

SampleReport take_sample(Session& session, const Config& cfg);

// Raw, unaggregated and untruncated process write snapshot for the GUI.
struct ProcessWrite {
    std::string name;
    uint64_t write_bytes = 0;
    std::optional<uint64_t> creation_filetime;
    std::optional<std::string> exe_path;
};

std::pair<std::vector<ProcessWrite>, uint32_t> process_write_snapshot();

} // namespace swc::collector
