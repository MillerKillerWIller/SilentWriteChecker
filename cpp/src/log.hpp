// Append-only logger below the workspace TEMP directory.
#pragma once

#include <string>

namespace swc {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

class Logger {
public:
    static bool create(const std::string& level, const std::wstring& dir, Logger& out, std::string& err);

    void debug(const std::string& msg) { write(LogLevel::Debug, "DEBUG", msg); }
    void info(const std::string& msg) { write(LogLevel::Info, "INFO", msg); }
    void warn(const std::string& msg) { write(LogLevel::Warn, "WARN", msg); }
    void error(const std::string& msg) { write(LogLevel::Error, "ERROR", msg); }

    const std::wstring& path() const { return path_; }

private:
    LogLevel min_level_ = LogLevel::Info;
    std::wstring path_;

    void write(LogLevel level, const char* name, const std::string& msg);
};

} // namespace swc
