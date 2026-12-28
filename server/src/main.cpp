#include "fourm_server/config.hpp"
#include "fourm_server/logger.hpp"
#include "fourm_server/server.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <mutex>
#include <queue>
#include <memory>

namespace {
std::atomic<bool> g_sigStop{false};
void OnSignal(int) {
    g_sigStop.store(true);
}

LONG WINAPI ServerCrashFilter(EXCEPTION_POINTERS* ep) {
    uintptr_t addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    HANDLE proc = GetCurrentProcess();
    SymInitialize(proc, nullptr, TRUE);
    char symBuf[sizeof(SYMBOL_INFO) + 256] = {};
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(symBuf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen = 255;
    DWORD64 disp = 0;
    std::string symName = "unknown";
    if (SymFromAddr(proc, addr, &disp, sym)) {
        symName = std::string(sym->Name) + "+" + std::to_string(disp);
    }
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD lineDisp = 0;
    std::string lineInfo;
    if (SymGetLineFromAddr64(proc, addr, &lineDisp, &line)) {
        lineInfo = std::string(" at ") + line.FileName + ":" + std::to_string(line.LineNumber);
    }
    char buf[512];
    std::snprintf(buf, sizeof(buf),
        "code=0x%08lX addr=0x%llX (rva=0x%llX) sym=%s%s",
        ep->ExceptionRecord->ExceptionCode,
        static_cast<unsigned long long>(addr),
        static_cast<unsigned long long>(addr - base),
        symName.c_str(), lineInfo.c_str());
    fourm::server::Logger::Log(fourm::server::LogLevel::Error, "CRASH", buf);
    return EXCEPTION_EXECUTE_HANDLER;
}
} // namespace

int main(int argc, char** argv) {
    SetUnhandledExceptionFilter(ServerCrashFilter);
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    std::string cfgPath = (argc >= 2) ? argv[1] : "server.cfg";
    if (argc < 2 && !std::filesystem::exists(cfgPath) && std::filesystem::exists("citmp-server.yml")) {
        cfgPath = "citmp-server.yml";
    }

    fourm::server::ServerConfig cfg;
    bool loaded = false;
    try { loaded = fourm::server::ServerConfig::LoadFromFile(cfgPath, cfg); }
    catch (const std::invalid_argument&) {
        fourm::server::Logger::Init("logs/fourm_server.log", fourm::server::LogLevel::Error);
        fourm::server::Logger::Log(fourm::server::LogLevel::Error, "Config", "Invalid numeric value in " + cfgPath);
        return 1;
    }
    if (!loaded) {
        fourm::server::Logger::Init("logs/fourm_server.log", fourm::server::LogLevel::Info);
        if (argc >= 2) {
            fourm::server::Logger::Log(fourm::server::LogLevel::Error, "Config", "Cannot read requested file " + cfgPath);
            return 1;
        }
        fourm::server::Logger::Log(fourm::server::LogLevel::Warn, "Config", "Could not open '" + cfgPath + "', using defaults.");
    } else {
        auto lvl = fourm::server::LogLevel::Info;
        if (cfg.logLevel == "debug") lvl = fourm::server::LogLevel::Debug;
        else if (cfg.logLevel == "warn") lvl = fourm::server::LogLevel::Warn;
        else if (cfg.logLevel == "error") lvl = fourm::server::LogLevel::Error;
        fourm::server::Logger::Init("logs/fourm_server.log", lvl);
    }

    fourm::server::Server server(cfg);
    if (!server.Start()) {
        fourm::server::Logger::Shutdown();
        return 1;
    }

    struct Console {
        std::mutex mutex;
        std::queue<std::string> lines;
    };
    auto console = std::make_shared<Console>();
    std::thread([console]() {
        std::string line;
        while (std::getline(std::cin, line)) {
            std::lock_guard lock(console->mutex);
            console->lines.push(line);
            if (line == "quit" || line == "exit") break;
        }
    }).detach();

    timeBeginPeriod(1);
    while (server.IsRunning() && !g_sigStop.load()) {
        std::queue<std::string> lines;
        {
            std::lock_guard lock(console->mutex);
            lines.swap(console->lines);
        }
        while (!lines.empty() && server.IsRunning()) {
            server.HandleConsoleCommand(lines.front());
            lines.pop();
        }
        server.Tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    timeEndPeriod(1);

    server.Stop();
    fourm::server::Logger::Shutdown();
    return 0;
}
