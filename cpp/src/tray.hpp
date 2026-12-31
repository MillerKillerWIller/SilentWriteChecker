// Win32 System Tray: icon + right-click menu + rolling alerting + history flush.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "config.hpp"
#include "collector.hpp"
#include "history.hpp"
#include "log.hpp"
#include "rolling.hpp"

namespace swc::tray {

enum class Cmd { OpenGui = 1, TogglePause, ScanNow, Exit };

struct TrayState;

bool run_tray(const std::wstring* config_path, std::string& err);

} // namespace swc::tray