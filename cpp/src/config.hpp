// Config model: JSON file at <TEMP>\config.json, strict validation
// (unknown keys are errors), created with defaults on first run.
// The optional "ui" block controls the GUI, tray and history behaviour.
#pragma once

#include "json.hpp"
#include "types.hpp"

#include <string>

namespace swc {

// Full config including the "ui" block (written to config.json).
Json config_to_json(const Config& cfg);
// Config as embedded in scan/monitor JSON reports. The "ui" block is
// deliberately omitted so the scan JSON schema stays unchanged.
Json config_to_report_json(const Config& cfg);
bool config_from_json(const Json& root, Config& out, std::string& err);
bool config_validate(const Config& cfg, std::string& err);
bool config_load_or_create(const std::wstring& path, Config& out, bool& created, std::string& err);
// Writes the full config (including "ui") as pretty JSON.
bool write_config(const std::wstring& path, const Config& cfg, std::string& err);

// "ui" block helpers (parsed/validated as part of config_from_json).
Json ui_config_to_json(const UiConfig& ui);
bool ui_config_from_json(const Json& v, UiConfig& out, std::string& err);
bool ui_config_validate(const UiConfig& ui, std::string& err);

} // namespace swc