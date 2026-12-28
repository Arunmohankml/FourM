#include "fourm_server/logger.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>

namespace fourm::server {

namespace {
std::mutex g_logMutex;
std::ofstream g_logFile;
LogLevel g_minLevel = LogLevel::Info;

WORD ColorForLevel(LogLevel lvl) {
    switch (lvl) {
        case LogLevel::Debug: return FOREGROUND_INTENSITY;
        case LogLevel::Info:  return FOREGROUND_GREEN | FOREGROUND_BLUE | FOREGROUND_INTENSITY;
        case LogLevel::Warn:  return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_INTENSITY;
        case LogLevel::Error: return FOREGROUND_RED | FOREGROUND_INTENSITY;
    }
    return FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
}

const char* LabelForLevel(LogLevel lvl) {
    switch (lvl) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO ";
        case LogLevel::Warn:  return "WARN ";
        case LogLevel::Error: return "ERROR";
    }
    return "INFO ";
}
} // namespace

void Logger::Init(const std::string& logFilePath, LogLevel minLevel) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_minLevel = minLevel;
    if (!logFilePath.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::path(logFilePath).parent_path(), ec);
        g_logFile.open(logFilePath, std::ios::app);
    }
}

void Logger::Shutdown() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile.is_open()) {
        g_logFile.close();
    }
}

void Logger::SetLevel(LogLevel level) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_minLevel = level;
}

void Logger::Log(LogLevel level, const std::string& tag, const std::string& msg) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (static_cast<int>(level) < static_cast<int>(g_minLevel)) {
        return;
    }

    auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm tmNow{};
    localtime_s(&tmNow, &now);
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmNow);

    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO csbi{};
    WORD oldAttr = FOREGROUND_RED | FOREGROUND_GREEN | FOREGROUND_BLUE;
    if (GetConsoleScreenBufferInfo(hOut, &csbi)) {
        oldAttr = csbi.wAttributes;
    }

    SetConsoleTextAttribute(hOut, FOREGROUND_INTENSITY);
    std::cout << "[" << ts << "] ";
    SetConsoleTextAttribute(hOut, ColorForLevel(level));
    std::cout << "[" << LabelForLevel(level) << "] ";
    SetConsoleTextAttribute(hOut, oldAttr);
    std::cout << "[" << tag << "] " << msg << "\n";
    if (level >= LogLevel::Warn) std::cout.flush();

    if (g_logFile.is_open()) {
        g_logFile << "[" << ts << "] [" << LabelForLevel(level) << "] [" << tag << "] " << msg << "\n";
        if (level >= LogLevel::Warn || tag == "Sync") g_logFile.flush();
    }
}

} // namespace fourm::server
