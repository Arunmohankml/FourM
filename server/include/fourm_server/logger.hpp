#pragma once

#include <string>

namespace fourm::server {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

class Logger {
public:
    static void Init(const std::string& logFilePath, LogLevel minLevel = LogLevel::Info);
    static void Shutdown();
    static void SetLevel(LogLevel level);
    static void Log(LogLevel level, const std::string& tag, const std::string& msg);
};

} // namespace fourm::server
