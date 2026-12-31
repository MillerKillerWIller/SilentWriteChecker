// Config model: JSON file at <TEMP>\config.json, strict validation
// (unknown keys are errors), created with defaults on first run.
#pragma once

#include "json.hpp"
#include "types.hpp"

#include <string>

namespace swc {

Json config_to_json(const Config& cfg);
bool config_from_json(const Json& root, Config& out, std::string& err);
bool config_validate(const Config& cfg, std::string& err);
bool config_load_or_create(const std::wstring& path, Config& out, bool& created, std::string& err);

} // namespace swc
