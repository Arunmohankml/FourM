#include "fourm_client/gtaiv_adapter.hpp"
#include "fourm_client/client_network.hpp"
#include "nlohmann/json.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <atomic>
#include <chrono>
#include <fstream>
#include <memory>
#include <thread>

namespace {
std::atomic<bool> g_running{false};
std::thread g_worker;
HMODULE g_selfModule = nullptr;

void ClientLog(const std::string& msg) {
    fourm::client::GTAIVAdapter::Log(msg);
}

static void LogExceptionRecord(const char* tag, PEXCEPTION_POINTERS ep) {
    uintptr_t addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    uintptr_t gtaBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    uintptr_t dllBase = reinterpret_cast<uintptr_t>(g_selfModule);

    HMODULE hitMod = nullptr;
    char modName[MAX_PATH] = "unknown";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(addr), &hitMod) && hitMod) {
        GetModuleFileNameA(hitMod, modName, MAX_PATH);
        const char* slash = std::strrchr(modName, '\\');
        if (slash) std::memmove(modName, slash + 1, std::strlen(slash + 1) + 1);
    }
    uintptr_t modBase = hitMod ? reinterpret_cast<uintptr_t>(hitMod) : 0;

    char buf[512];
    std::snprintf(buf, sizeof(buf),
        "[%s] code=0x%08lX mod=%s+0x%08X addr=0x%08X (gtaBase=0x%08X rva=0x%08X, dllBase=0x%08X) "
        "phase=%s lastNative=0x%08X resource=%s "
        "EAX=0x%08lX ECX=0x%08lX EDX=0x%08lX EBX=0x%08lX ESP=0x%08lX EBP=0x%08lX",
        tag, ep->ExceptionRecord->ExceptionCode, modName, static_cast<unsigned int>(addr - modBase),
        static_cast<unsigned int>(addr),
        static_cast<unsigned int>(gtaBase),
        static_cast<unsigned int>(addr - gtaBase),
        static_cast<unsigned int>(dllBase),
        fourm::client::GTAIVAdapter::GetCurrentSyncPhase(),
        fourm::client::GTAIVAdapter::GetLastNativeHash(),
        fourm::client::GTAIVAdapter::GetCurrentLuaResource(),
        ep->ContextRecord->Eax, ep->ContextRecord->Ecx, ep->ContextRecord->Edx,
        ep->ContextRecord->Ebx, ep->ContextRecord->Esp, ep->ContextRecord->Ebp);
    ClientLog(buf);
}

static void WriteCrashMinidumpOnce(const char* tag, PEXCEPTION_POINTERS ep) {
    static std::atomic<bool> s_dumpWritten{false};
    if (s_dumpWritten.exchange(true)) return;

    SYSTEMTIME st{};
    GetLocalTime(&st);
    char dmpName[96];
    std::snprintf(dmpName, sizeof(dmpName),
                  "fourm_crash_%04u%02u%02u_%02u%02u%02u.dmp",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    HMODULE hDbg = LoadLibraryA("dbghelp.dll");
    bool dumped = false;
    if (hDbg) {
        struct MiniDumpExcInfo {
            DWORD ThreadId;
            PEXCEPTION_POINTERS ExceptionPointers;
            BOOL ClientPointers;
        };
        using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, int, void*, void*, void*);
        auto fnDump = reinterpret_cast<MiniDumpWriteDumpFn>(GetProcAddress(hDbg, "MiniDumpWriteDump"));
        if (fnDump) {
            HANDLE hFile = CreateFileA(dmpName, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hFile != INVALID_HANDLE_VALUE) {
                MiniDumpExcInfo mei{GetCurrentThreadId(), ep, FALSE};
                // MiniDumpNormal(0) | MiniDumpWithIndirectlyReferencedMemory(0x40) | MiniDumpScanMemory(0x10)
                dumped = fnDump(GetCurrentProcess(), GetCurrentProcessId(), hFile, 0x50, &mei, nullptr, nullptr) != FALSE;
                CloseHandle(hFile);
            }
        }
        FreeLibrary(hDbg);
    }

    uintptr_t addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    HMODULE hitMod = nullptr;
    char modName[MAX_PATH] = "unknown";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(addr), &hitMod) && hitMod) {
        GetModuleFileNameA(hitMod, modName, MAX_PATH);
    }
    std::ofstream txt("FourM_Crash.txt", std::ios::app);
    if (txt.is_open()) {
        txt << "=== FOURM CRASH (" << tag << ") "
            << st.wYear << "-" << st.wMonth << "-" << st.wDay << " "
            << st.wHour << ":" << st.wMinute << ":" << st.wSecond << " ===\n"
            << "Exception: 0x" << std::hex << ep->ExceptionRecord->ExceptionCode << std::dec << "\n"
            << "Module: " << modName << " (EIP=0x" << std::hex << addr << std::dec << ")\n"
            << "SyncPhase: " << fourm::client::GTAIVAdapter::GetCurrentSyncPhase() << "\n"
            << "LastNative: 0x" << std::hex << fourm::client::GTAIVAdapter::GetLastNativeHash() << std::dec << "\n"
            << "ActiveResource: " << fourm::client::GTAIVAdapter::GetCurrentLuaResource() << "\n"
            << "Minidump: " << (dumped ? dmpName : "failed") << "\n\n";
    }
    ClientLog(std::string("[CrashDump] ") + (dumped ? dmpName : "minidump-failed") +
              " phase=" + fourm::client::GTAIVAdapter::GetCurrentSyncPhase() +
              " resource=" + fourm::client::GTAIVAdapter::GetCurrentLuaResource());
}

LONG CALLBACK FourMCrashVeh(PEXCEPTION_POINTERS ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO &&
        code != EXCEPTION_STACK_OVERFLOW) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    uintptr_t addr = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    HMODULE hitMod = nullptr;
    char modName[MAX_PATH] = "";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(addr), &hitMod) && hitMod) {
        GetModuleFileNameA(hitMod, modName, MAX_PATH);
    }
    if (std::strstr(modName, "WININET.dll") || std::strstr(modName, "wininet.dll")) {
        static std::atomic<bool> s_loggedWininet{false};
        if (!s_loggedWininet.exchange(true)) {
            LogExceptionRecord("VEH-WININET", ep);
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }

    static std::atomic<int> s_logged{0};
    if (s_logged.fetch_add(1) < 16) {
        LogExceptionRecord("CRASH", ep);
    }
    if (!fourm::client::GTAIVAdapter::IsInsideSehGuard() && code != EXCEPTION_STACK_OVERFLOW) {
        WriteCrashMinidumpOnce("VEH", ep);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

LONG WINAPI FourMUnhandledFilter(PEXCEPTION_POINTERS ep) {
    LogExceptionRecord("FATAL", ep);
    WriteCrashMinidumpOnce("UNHANDLED", ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

DWORD WINAPI ClientMainThread(LPVOID) {
    fourm::client::GTAIVAdapter adapter;
    ClientLog("[Client] Thread started, waiting 4000ms for GTAIV init...");
    for (int w = 0; w < 80 && g_running.load(); ++w) {
        adapter.PollGameWindow();
        Sleep(50);
    }
    if (!g_running.load()) return 0;

    ClientLog("[Client] Initializing GTAIVAdapter...");
    if (!adapter.Initialize()) {
        ClientLog("[Client] GTAIVAdapter::Initialize failed");
        return 1;
    }
    adapter.PollGameWindow();
    ClientLog("[Client] GTAIVAdapter initialized, version=" + adapter.GetGameVersionString());

    fourm::client::ClientNetwork net(adapter);

    std::wstring connectPathW = L"fourm_connect.json";
    {
        wchar_t exePathBuf[MAX_PATH] = {};
        if (GetModuleFileNameW(nullptr, exePathBuf, MAX_PATH) > 0) {
            std::wstring ep(exePathBuf);
            auto sl = ep.find_last_of(L"\\/");
            if (sl != std::wstring::npos) {
                connectPathW = ep.substr(0, sl + 1) + L"fourm_connect.json";
            }
        }
    }

    auto loadConnectConfig = [&]() {
        struct ConnectCfg {
            std::string host = "127.0.0.1";
            uint16_t port = fourm::DEFAULT_PORT;
            std::string playerName = "Player";
            std::string password;
            std::string cacheDir;
            std::string launcherUiUrl;
            bool autoConnect = false;
            bool preloadMode = false;
        } out;
        std::ifstream cfg(connectPathW.c_str());
        if (cfg.is_open()) {
            try {
                auto j = nlohmann::json::parse(cfg);
                out.host = j.value("host", out.host);
                out.port = static_cast<uint16_t>(j.value("port", static_cast<int>(out.port)));
                out.playerName = j.value("nickname", out.playerName);
                out.password = j.value("password", out.password);
                out.cacheDir = j.value("cacheDir", out.cacheDir);
                out.launcherUiUrl = j.value("launcherUiUrl", out.launcherUiUrl);
                out.autoConnect = j.value("autoConnect", false);
                out.preloadMode = j.value("preloadMode", false);
            } catch (...) {}
        }
        return out;
    };

    auto cfgInit = loadConnectConfig();
    if (!cfgInit.cacheDir.empty()) {
        net.SetCacheDir(cfgInit.cacheDir);
    }

    HANDLE hConnectEvent = CreateEventW(nullptr, TRUE, FALSE, L"Local\\FourMConnectNow");
    bool hasConnectedOnce = false;
    bool launcherUiShown = false;

    if (cfgInit.autoConnect) {
        hasConnectedOnce = true;
        adapter.SetPreloadStandby(false);
        ClientLog("[Client] Connecting to " + cfgInit.host + ":" + std::to_string(cfgInit.port) + " as " + cfgInit.playerName);
        net.Connect(cfgInit.host, cfgInit.port, cfgInit.playerName, cfgInit.password);
    } else if (cfgInit.preloadMode || !cfgInit.launcherUiUrl.empty()) {
        adapter.SetPreloadStandby(true);
        ClientLog("[Client] In-game Launcher standby active; waiting for Connect...");
    }

    int pollCounter = 0;
    timeBeginPeriod(1);
    while (g_running.load()) {
        if (!hasConnectedOnce) {
            adapter.PollGameWindow();
            if (!launcherUiShown && !cfgInit.launcherUiUrl.empty() && adapter.GetGameWindowHandle() != nullptr) {
                launcherUiShown = net.EnsureLauncherUi(cfgInit.launcherUiUrl);
            }
            if (launcherUiShown && (pollCounter % 25 == 0)) {
                net.SyncOverlayBounds();
            }
            bool signaled = (hConnectEvent && WaitForSingleObject(hConnectEvent, 0) == WAIT_OBJECT_0);
            if (signaled || (++pollCounter % 10 == 0)) {
                auto cfgNow = loadConnectConfig();
                if (signaled || cfgNow.autoConnect) {
                    if (hConnectEvent) ResetEvent(hConnectEvent);
                    if (!cfgNow.cacheDir.empty()) {
                        net.SetCacheDir(cfgNow.cacheDir);
                    }
                    net.HideLauncherUi();
                    adapter.SetPreloadStandby(false);
                    hasConnectedOnce = true;
                    ClientLog("[Client] Connect signal triggered -> connecting to " +
                              cfgNow.host + ":" + std::to_string(cfgNow.port) + " as " + cfgNow.playerName);
                    net.Connect(cfgNow.host, cfgNow.port, cfgNow.playerName, cfgNow.password);
                }
            }
        }
        net.Tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    timeEndPeriod(1);

    if (hConnectEvent) CloseHandle(hConnectEvent);

    net.Disconnect();
    adapter.Shutdown();
    ClientLog("[Client] Clean shutdown");
    return 0;
}
} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        {
            std::ofstream f("fourm_client.log", std::ios::trunc);
        }
        ClientLog("[Client] DLL_PROCESS_ATTACH");
        AddVectoredExceptionHandler(1, FourMCrashVeh);
        SetUnhandledExceptionFilter(FourMUnhandledFilter);
        fourm::client::GTAIVAdapter::ApplyEarlyPatches();
        g_running.store(true);
        g_worker = std::thread([]() { ClientMainThread(nullptr); });
    } else if (reason == DLL_PROCESS_DETACH) {
        g_running.store(false);
        if (g_worker.joinable()) g_worker.join();
    }
    return TRUE;
}
