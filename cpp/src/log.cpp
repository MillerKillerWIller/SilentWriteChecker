#include "log.hpp"

#include "temp_path.hpp"
#include "util.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>

namespace swc {

bool Logger::create(const std::string& level, const std::wstring& dir, Logger& out, std::string& err) {
    LogLevel min_level = LogLevel::Info;
    if (level == "debug") {
        min_level = LogLevel::Debug;
    } else if (level == "info") {
        min_level = LogLevel::Info;
    } else if (level == "warn") {
        min_level = LogLevel::Warn;
    } else if (level == "error") {
        min_level = LogLevel::Error;
    } else {
        err = "config \"log_level\" is invalid: " + level;
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(dir), ec);
    if (ec) {
        err = "cannot create log directory " + temp_path::to_utf8(dir) + ": " + ec.message();
        return false;
    }
    std::wstring path = temp_path::join(dir, L"silentwritechecker.log");
    {
        std::ofstream probe(std::filesystem::path(path), std::ios::binary | std::ios::app);
        if (!probe.good()) {
            err = "cannot open log file " + temp_path::to_utf8(path);
            return false;
        }
    }
    out.min_level_ = min_level;
    out.path_ = path;
    return true;
}

void Logger::write(LogLevel level, const char* name, const std::string& msg) {
    if (static_cast<int>(level) < static_cast<int>(min_level_) || path_.empty()) {
        return;
    }
    std::string line = util::format_utc(util::now_unix_secs()) + " [" + name + "] " + msg + "\n";
    std::ofstream file(std::filesystem::path(path_), std::ios::binary | std::ios::app);
    bool ok = false;
    if (file) {
        file.write(line.data(), static_cast<std::streamsize>(line.size()));
        file.flush();
        ok = static_cast<bool>(file);
    }
    if (!ok) {
        std::cerr << line;
    }
    if (level == LogLevel::Warn || level == LogLevel::Error) {
        std::cerr << line;
    }
}

} // namespace swc
