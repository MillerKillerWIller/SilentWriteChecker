// JSON/text report rendering and export below the workspace TEMP directory.
#pragma once

#include "json.hpp"
#include "types.hpp"

#include <string>
#include <vector>

namespace swc::report {

extern const char* const LIMITATIONS[7];

Json build_json(const SampleReport& report, const Config& cfg);
std::string render_text(const SampleReport& report, const Config& cfg);

// Writes JSON and/or text reports for each stem below out_dir. Returns false
// and fills err on failure.
bool write_reports(const SampleReport& report, const Config& cfg, const std::wstring& out_dir,
                   const std::vector<std::string>& stems, std::vector<std::wstring>& written, std::string& err);

} // namespace swc::report
