#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shlobj.h>
#pragma comment(lib, "shell32.lib")
#include <shellapi.h>
#include <tlhelp32.h>
#include <objbase.h>
#include <objidl.h>
#include <gdiplus.h>

#include "nlohmann/json.hpp"
#include "fourm/udp_socket.hpp"
#include "fourm/packfile.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr UINT WM_APP_ENTER_GAME = WM_APP + 1;
constexpr UINT WM_APP_RESTORE_LAUNCHER = WM_APP + 2;
constexpr UINT_PTR TIMER_EMBED_MONITOR = 1;

struct EventRegistrationToken {
    int64_t value;
};

struct COREWEBVIEW2_COLOR {
    BYTE A;
    BYTE R;
    BYTE G;
    BYTE B;
};

static const GUID IID_ICoreWebView2Controller2_Local =
    {0xc979903e, 0xd4ca, 0x4228, {0x92, 0xeb, 0x47, 0xee, 0x3f, 0xa9, 0x6e, 0xab}};

struct ICoreWebView2;
struct ICoreWebView2Controller;
struct ICoreWebView2Controller2;
struct ICoreWebView2Environment;

struct ICoreWebView2CreateCoreWebView2ControllerCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode, ICoreWebView2Controller* createdController) = 0;
};

struct ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode, ICoreWebView2Environment* createdEnvironment) = 0;
};

struct ICoreWebView2 : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Settings(IUnknown** settings) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Source(LPWSTR* uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE Navigate(LPCWSTR uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE NavigateToString(LPCWSTR htmlContent) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NavigationStarting(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NavigationStarting(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ContentLoading(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ContentLoading(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SourceChanged(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SourceChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_HistoryChanged(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_HistoryChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NavigationCompleted(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NavigationCompleted(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameNavigationStarting(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameNavigationStarting(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FrameNavigationCompleted(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FrameNavigationCompleted(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ScriptDialogOpening(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ScriptDialogOpening(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_PermissionRequested(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_PermissionRequested(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ProcessFailed(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ProcessFailed(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE AddScriptToExecuteOnDocumentCreated(LPCWSTR, IUnknown*) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveScriptToExecuteOnDocumentCreated(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecuteScript(LPCWSTR, IUnknown*) = 0;
    virtual HRESULT STDMETHODCALLTYPE CapturePreview(int, IUnknown*, IUnknown*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reload() = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsJson(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsString(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_WebMessageReceived(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_WebMessageReceived(EventRegistrationToken) = 0;
};

struct ICoreWebView2Controller : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_IsVisible(BOOL* isVisible) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_IsVisible(BOOL isVisible) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Bounds(RECT* bounds) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_Bounds(RECT bounds) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ZoomFactor(double* zoomFactor) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ZoomFactor(double zoomFactor) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ZoomFactorChanged(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ZoomFactorChanged(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBoundsAndZoomFactor(RECT bounds, double zoomFactor) = 0;
    virtual HRESULT STDMETHODCALLTYPE MoveFocus(int reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_MoveFocusRequested(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_MoveFocusRequested(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_GotFocus(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_GotFocus(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_LostFocus(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_LostFocus(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_AcceleratorKeyPressed(IUnknown*, EventRegistrationToken*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_AcceleratorKeyPressed(EventRegistrationToken) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ParentWindow(HWND* parentWindow) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_ParentWindow(HWND parentWindow) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyParentWindowPositionChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_CoreWebView2(ICoreWebView2** coreWebView2) = 0;
};

struct ICoreWebView2Controller2 : public ICoreWebView2Controller {
    virtual HRESULT STDMETHODCALLTYPE get_DefaultBackgroundColor(COREWEBVIEW2_COLOR* backgroundColor) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_DefaultBackgroundColor(COREWEBVIEW2_COLOR backgroundColor) = 0;
};

struct ICoreWebView2Environment : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE CreateCoreWebView2Controller(
        HWND parentWindow, ICoreWebView2CreateCoreWebView2ControllerCompletedHandler* handler) = 0;
};

using CreateWebViewEnvFn = HRESULT(STDAPICALLTYPE*)(
    bool checkEdgeDevOverrides, int runtimeType, PCWSTR userDataFolder,
    IUnknown* environmentOptions, ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* handler);

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

HMODULE LoadLauncherWebViewDll() {
    const wchar_t* bases[] = {
        L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application",
        L"C:\\Program Files\\Microsoft\\EdgeWebView\\Application"
    };
    for (const wchar_t* base : bases) {
        std::error_code ec;
        if (!fs::exists(base, ec)) continue;
        for (const auto& entry : fs::directory_iterator(base, ec)) {
            if (!entry.is_directory()) continue;
            fs::path candidate = entry.path() / "EBWebView" / "x64" / "EmbeddedBrowserWebView.dll";
            if (fs::exists(candidate, ec)) {
                HMODULE mod = LoadLibraryW(candidate.c_str());
                if (mod) return mod;
            }
        }
    }
    return nullptr;
}

template <typename Fn>
class LauncherComHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    explicit LauncherComHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG c = --ref_;
        if (c == 0) delete this;
        return c;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        fn_(hr, env);
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    Fn fn_;
};

template <typename Fn>
class LauncherCtrlHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    explicit LauncherCtrlHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG c = --ref_;
        if (c == 0) delete this;
        return c;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* ctrl) override {
        fn_(hr, ctrl);
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    Fn fn_;
};

std::set<DWORD> FindAllGtaPids() {
    std::set<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"GTAIV.exe") == 0) {
                pids.insert(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

struct EnumGtaWndCtx {
    DWORD pid = 0;
    HWND best = nullptr;
};

BOOL CALLBACK EnumGtaWindowProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumGtaWndCtx*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    if (GetParent(hwnd) != nullptr) return TRUE;

    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, 128);
    if (_wcsicmp(cls, L"grcWindow") == 0) {
        ctx->best = hwnd;
        return FALSE;
    }
    if (_wcsicmp(cls, L"IME") == 0 || _wcsicmp(cls, L"MSCTFIME UI") == 0 ||
        wcsstr(cls, L"Chrome") != nullptr || wcsstr(cls, L"Edge") != nullptr) {
        return TRUE;
    }
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    if ((rc.right - rc.left) >= 200 && (rc.bottom - rc.top) >= 200 && !ctx->best) {
        ctx->best = hwnd;
    }
    return TRUE;
}

HWND FindGtaWindowByPid(DWORD pid) {
    if (!pid) return nullptr;
    EnumGtaWndCtx ctx{pid, nullptr};
    EnumWindows(EnumGtaWindowProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.best;
}

struct LauncherConfig {
    std::string nickname = "Player";
    std::string gtaPath;
    std::vector<std::string> favorites = {"127.0.0.1:30120"};
    std::vector<std::string> recents;
    std::string discoveryUrl;
    int lastGtaWidth = 0;
    int lastGtaHeight = 0;
    int lastGtaX = -1;
    int lastGtaY = -1;
    bool discordRpc = true;
    bool discordShowChar = true;
    bool crashUploadConsent = false;
    bool autoInstallFusionFix = false;
    bool fusionFixEnabled = true;
    std::string displayMode = "fullscreen"; // "fullscreen" or "windowed"
    std::vector<std::string> commandlineFlags = {"-norestrictions", "-nomemrestrict", "-availablevidmem 4096"};
    std::string commandlineCustom;
};

std::string BrowseForGtaFolder() {
    char buf[MAX_PATH] = {};
    BROWSEINFOA bi{};
    bi.lpszTitle = "Select your GTA IV folder (containing GTAIV.exe)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return {};
    if (SHGetPathFromIDListA(pidl, buf)) {
        CoTaskMemFree(pidl);
        return std::string(buf);
    }
    CoTaskMemFree(pidl);
    return {};
}

void WriteGtaCommandlineFile(const std::string& gtaPath, int width, int height,
                             const std::string& displayMode,
                             const std::vector<std::string>& flags, const std::string& custom) {
    if (gtaPath.empty() || !fs::exists(gtaPath)) return;
    // 1) Write clean non-conflicting commandline.txt for GTA IV startup
    std::ofstream cf((fs::path(gtaPath) / "commandline.txt").string(), std::ios::trunc);
    if (cf.is_open()) {
        if (width >= 640 && height >= 480) {
            cf << "-width " << width << "\n-height " << height << "\n";
        }
        // Always launch D3D9 in windowed mode; FourMClient.dll stretches WS_POPUP to full monitor
        // for fullscreen & borderless (works at any reduced resolution with zero crashes/Alt-Tab bugs).
        if (displayMode == "borderless" || displayMode == "fullscreen") {
            cf << "-windowed\n-borderless\n";
        } else {
            cf << "-windowed\n";
        }
        for (const auto& fl : flags) {
            if (fl.empty() || fl.rfind("-width", 0) == 0 || fl.rfind("-height", 0) == 0 ||
                fl == "-fullscreen" || fl == "-windowed" || fl == "-borderless") {
                continue;
            }
            cf << fl << "\n";
        }
        if (!custom.empty()) {
            cf << custom << "\n";
        }
    }
    // 2) Single source of truth read directly by FourMClient.dll (Hooked_Reset + ApplyDisplayModeToWindow)
    nlohmann::json dj = {
        {"displayMode", displayMode},
        {"width", width >= 640 ? width : 1280},
        {"height", height >= 480 ? height : 720}
    };
    std::ofstream df((fs::path(gtaPath) / "fourm_display.json").string(), std::ios::trunc);
    if (df.is_open()) df << dj.dump(2);
}

nlohmann::json CollectCrashReports(const std::string& gtaPath, const std::string& gtaVersion) {
    nlohmann::json out = nlohmann::json::object();
    out["gtaVersion"] = gtaVersion;
    out["clientBuild"] = "FourM 2026.12";
    out["dumps"] = nlohmann::json::array();
    out["hasCrash"] = false;
    out["crashSummary"] = "";
    out["problemResource"] = "";
    out["logTail"] = "";
    if (gtaPath.empty() || !fs::exists(gtaPath)) return out;

    fs::path dir(gtaPath);
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file()) continue;
        std::string fn = entry.path().filename().string();
        if (fn.rfind("fourm_crash_", 0) == 0 && entry.path().extension() == ".dmp") {
            out["dumps"].push_back({{"name", fn}, {"size", static_cast<uint64_t>(entry.file_size(ec))}});
            out["hasCrash"] = true;
        }
    }
    fs::path crashTxt = dir / "FourM_Crash.txt";
    if (fs::exists(crashTxt)) {
        std::ifstream f(crashTxt);
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        out["hasCrash"] = true;
        if (content.size() > 2000) content = content.substr(content.size() - 2000);
        out["crashSummary"] = content;
        auto rPos = content.find("resource=");
        if (rPos != std::string::npos) {
            size_t rEnd = content.find_first_of(" \r\n", rPos + 9);
            out["problemResource"] = content.substr(rPos + 9, rEnd == std::string::npos ? 64 : (rEnd - rPos - 9));
        }
    }
    fs::path clientLog = dir / "fourm_client.log";
    if (fs::exists(clientLog)) {
        std::ifstream f(clientLog);
        std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (content.size() > 2500) content = content.substr(content.size() - 2500);
        out["logTail"] = content;
    }
    return out;
}

struct GtaInstallInfo {
    bool found = false;
    bool compatible = false;
    bool isX86 = false;
    std::string path;
    std::string exePath;
    std::string version = "Not Found";
    std::string statusMessage;
};

std::string ReadRegistryStr(HKEY root, const char* subkey, const char* valueName) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExA(root, subkey, 0, KEY_READ | KEY_WOW64_32KEY, &hKey) != ERROR_SUCCESS) {
        return {};
    }
    char buf[MAX_PATH] = {};
    DWORD sz = sizeof(buf);
    DWORD type = 0;
    std::string out;
    if (RegQueryValueExA(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS && type == REG_SZ) {
        out = buf;
    }
    RegCloseKey(hKey);
    return out;
}

GtaInstallInfo InspectGtaDirectory(const std::string& dir) {
    GtaInstallInfo info;
    info.path = dir;
    if (dir.empty()) {
        info.statusMessage = "No GTA IV directory configured.";
        return info;
    }
    fs::path exe = fs::path(dir) / "GTAIV.exe";
    if (!fs::exists(exe)) {
        info.statusMessage = "GTAIV.exe not found in: " + dir;
        return info;
    }
    info.found = true;
    info.exePath = exe.string();

    // Verify x86 PE machine header
    std::ifstream f(exe, std::ios::binary);
    if (f.is_open()) {
        IMAGE_DOS_HEADER dos{};
        f.read(reinterpret_cast<char*>(&dos), sizeof(dos));
        if (dos.e_magic == IMAGE_DOS_SIGNATURE) {
            f.seekg(dos.e_lfanew, std::ios::beg);
            DWORD sig = 0;
            IMAGE_FILE_HEADER fh{};
            f.read(reinterpret_cast<char*>(&sig), sizeof(sig));
            f.read(reinterpret_cast<char*>(&fh), sizeof(fh));
            if (sig == IMAGE_NT_SIGNATURE && fh.Machine == IMAGE_FILE_MACHINE_I386) {
                info.isX86 = true;
            }
        }
    }

    DWORD dummy = 0;
    DWORD vsz = GetFileVersionInfoSizeA(info.exePath.c_str(), &dummy);
    if (vsz > 0) {
        std::vector<uint8_t> buf(vsz);
        if (GetFileVersionInfoA(info.exePath.c_str(), 0, vsz, buf.data())) {
            VS_FIXEDFILEINFO* ffi = nullptr;
            UINT len = 0;
            if (VerQueryValueA(buf.data(), "\\", reinterpret_cast<LPVOID*>(&ffi), &len) && ffi) {
                std::ostringstream oss;
                oss << HIWORD(ffi->dwFileVersionMS) << "."
                    << LOWORD(ffi->dwFileVersionMS) << "."
                    << HIWORD(ffi->dwFileVersionLS) << "."
                    << LOWORD(ffi->dwFileVersionLS);
                info.version = oss.str();
            }
        }
    }

    if (!info.isX86) {
        info.statusMessage = "Invalid architecture (expected x86 GTAIV.exe)";
    } else if (info.version == "1.0.7.0" || info.version == "1.0.8.0" || info.version == "1.0.4.0" || info.version.rfind("1.2.0.", 0) == 0) {
        info.compatible = true;
        info.statusMessage = "Compatible GTA IV installation (" + info.version + ")";
    } else {
        info.compatible = false;
        info.statusMessage = "Unsupported GTA IV version (" + info.version + ")";
    }
    return info;
}

GtaInstallInfo AutoDetectGtaIV(const std::string& configuredPath) {
    if (!configuredPath.empty()) {
        auto res = InspectGtaDirectory(configuredPath);
        if (res.found) return res;
    }

    std::vector<std::string> candidates;
    std::string reg = ReadRegistryStr(HKEY_LOCAL_MACHINE, "SOFTWARE\\Rockstar Games\\Grand Theft Auto IV", "InstallFolder");
    if (!reg.empty()) candidates.push_back(reg);

    std::string steam = ReadRegistryStr(HKEY_LOCAL_MACHINE, "SOFTWARE\\Valve\\Steam", "InstallPath");
    if (!steam.empty()) {
        candidates.push_back((fs::path(steam) / "steamapps/common/Grand Theft Auto IV/GTAIV").string());
    }
    candidates.push_back("C:\\Program Files (x86)\\Steam\\steamapps\\common\\Grand Theft Auto IV\\GTAIV");
    candidates.push_back("C:\\Program Files\\Rockstar Games\\Grand Theft Auto IV");

    for (const auto& c : candidates) {
        auto res = InspectGtaDirectory(c);
        if (res.found) return res;
    }
    return InspectGtaDirectory(configuredPath);
}

void LoadConfig(const std::string& path, LauncherConfig& cfg) {
    std::ifstream f(path);
    if (!f.is_open()) return;
    try {
        auto j = nlohmann::json::parse(f);
        cfg.nickname = j.value("nickname", cfg.nickname);
        cfg.gtaPath = j.value("gtaPath", cfg.gtaPath);
        cfg.discoveryUrl = j.value("discoveryUrl", cfg.discoveryUrl);
        cfg.lastGtaWidth = j.value("lastGtaWidth", cfg.lastGtaWidth);
        cfg.lastGtaHeight = j.value("lastGtaHeight", cfg.lastGtaHeight);
        cfg.lastGtaX = j.value("lastGtaX", cfg.lastGtaX);
        cfg.lastGtaY = j.value("lastGtaY", cfg.lastGtaY);
        cfg.discordRpc = j.value("discordRpc", cfg.discordRpc);
        cfg.discordShowChar = j.value("discordShowChar", cfg.discordShowChar);
        cfg.crashUploadConsent = j.value("crashUploadConsent", cfg.crashUploadConsent);
        cfg.autoInstallFusionFix = j.value("autoInstallFusionFix", cfg.autoInstallFusionFix);
        cfg.fusionFixEnabled = j.value("fusionFixEnabled", cfg.fusionFixEnabled);
        cfg.displayMode = j.value("displayMode", cfg.displayMode);
        cfg.commandlineCustom = j.value("commandlineCustom", cfg.commandlineCustom);
        if (j.contains("commandlineFlags") && j["commandlineFlags"].is_array()) {
            cfg.commandlineFlags = j["commandlineFlags"].get<std::vector<std::string>>();
        }
        if (j.contains("favorites") && j["favorites"].is_array()) {
            cfg.favorites = j["favorites"].get<std::vector<std::string>>();
        }
        if (j.contains("recents") && j["recents"].is_array()) {
            cfg.recents = j["recents"].get<std::vector<std::string>>();
        }
    } catch (...) {}
}

void SaveConfig(const std::string& path, const LauncherConfig& cfg) {
    nlohmann::json j;
    j["nickname"] = cfg.nickname;
    j["gtaPath"] = cfg.gtaPath;
    j["discoveryUrl"] = cfg.discoveryUrl;
    j["favorites"] = cfg.favorites;
    j["recents"] = cfg.recents;
    j["discordRpc"] = cfg.discordRpc;
    j["discordShowChar"] = cfg.discordShowChar;
    j["crashUploadConsent"] = cfg.crashUploadConsent;
    j["autoInstallFusionFix"] = cfg.autoInstallFusionFix;
    j["fusionFixEnabled"] = cfg.fusionFixEnabled;
    j["displayMode"] = cfg.displayMode;
    j["commandlineFlags"] = cfg.commandlineFlags;
    j["commandlineCustom"] = cfg.commandlineCustom;
    if (cfg.lastGtaWidth > 0 && cfg.lastGtaHeight > 0) {
        j["lastGtaWidth"] = cfg.lastGtaWidth;
        j["lastGtaHeight"] = cfg.lastGtaHeight;
        j["lastGtaX"] = cfg.lastGtaX;
        j["lastGtaY"] = cfg.lastGtaY;
    }
    std::ofstream f(path);
    if (f.is_open()) f << j.dump(2);
}

void EnableLauncherDpiAwareness() {
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
        if (auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"))) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 = (HANDLE)-4
            if (fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)))) return;
        }
    }
    SetProcessDPIAware();
}

void ResolveConfiguredGtaSize(const std::string& gtaPath, const LauncherConfig& cfg,
                              int& outW, int& outH, int& outX, int& outY) {
    int screenW = (std::max)(640, GetSystemMetrics(SM_CXSCREEN));
    int screenH = (std::max)(480, GetSystemMetrics(SM_CYSCREEN));
    outW = screenW;
    outH = screenH;
    outX = 0;
    outY = 0;

    if (cfg.displayMode == "fullscreen" || cfg.displayMode == "borderless") {
        return;
    }

    int cmdW = 0, cmdH = 0;
    if (!gtaPath.empty()) {
        std::ifstream cf((fs::path(gtaPath) / "commandline.txt").string());
        std::string tok;
        while (cf >> tok) {
            std::string lower = tok;
            std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
            if (lower == "-width") {
                int v = 0;
                if (cf >> v && v >= 320 && v <= 7680) cmdW = v;
            } else if (lower == "-height") {
                int v = 0;
                if (cf >> v && v >= 240 && v <= 4320) cmdH = v;
            }
        }
    }
    if (cmdW > 0 && cmdH > 0) {
        outW = (std::min)(cmdW, screenW);
        outH = (std::min)(cmdH, screenH);
        return;
    }
    if (cfg.lastGtaWidth >= 320 && cfg.lastGtaHeight >= 240) {
        outW = (std::min)(cfg.lastGtaWidth, screenW);
        outH = (std::min)(cfg.lastGtaHeight, screenH);
        outX = cfg.lastGtaX;
        outY = cfg.lastGtaY;
    }
}

bool HttpGetRaw(const std::string& host, uint16_t port, const std::string& reqPath, std::string& outBody, uint64_t* outPingMs = nullptr) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
        return false;
    }

    SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) {
        freeaddrinfo(res);
        return false;
    }

    DWORD timeoutMs = (reqPath.rfind("/files/", 0) == 0) ? 5000 : 800;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    uint64_t t0 = fourm::UdpSocket::NowMs();
    bool ok = false;
    if (connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) == 0) {
        if (outPingMs) *outPingMs = fourm::UdpSocket::NowMs() - t0;
        std::string req = "GET " + reqPath + " HTTP/1.1\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
        send(s, req.data(), static_cast<int>(req.size()), 0);
        std::string resp;
        char buf[8192];
        int r = 0;
        while ((r = recv(s, buf, sizeof(buf), 0)) > 0) {
            resp.append(buf, r);
        }
        auto bodyPos = resp.find("\r\n\r\n");
        if (r == 0 && bodyPos != std::string::npos && resp.rfind("HTTP/1.1 200", 0) == 0) {
            outBody = resp.substr(bodyPos + 4);
            ok = true;
        }
    }
    closesocket(s);
    freeaddrinfo(res);
    return ok;
}

nlohmann::json ProbeHttpServer(const std::string& address) {
    nlohmann::json out;
    out["address"] = address;
    out["online"] = false;
    out["ping"] = -1;

    std::string host = address;
    uint16_t port = 30120;
    auto colon = address.rfind(':');
    if (colon != std::string::npos) {
        host = address.substr(0, colon);
        try {
            port = static_cast<uint16_t>(std::stoi(address.substr(colon + 1)));
        } catch (...) {
            return out;
        }
    }

    std::string body;
    uint64_t ping = 0;
    if (HttpGetRaw(host, port, "/info.json", body, &ping)) {
        try {
            auto info = nlohmann::json::parse(body);
            out["online"] = true;
            out["ping"] = ping;
            out["hostname"] = info.value("hostname", address);
            out["gamemode"] = info.value("gamemode", "Unknown");
            out["tags"] = info.value("tags", "");
            out["clients"] = info.value("clients", 0);
            out["maxclients"] = info.value("maxclients", 32);
            out["password"] = info.value("password", false);
            out["game"] = info.value("game", "gta4");
        } catch (...) {}
    }
    return out;
}

std::string MimeTypeForExt(const std::string& ext) {
    if (ext == ".html") return "text/html; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".js") return "application/javascript; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".png") return "image/png";
    if (ext == ".ico") return "image/x-icon";
    return "application/octet-stream";
}

void SendHttpResponse(SOCKET c, const std::string& status, const std::string& contentType, const std::string& body) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status << "\r\n"
        << "Content-Type: " << contentType << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Cache-Control: no-store\r\n"
        << "Connection: close\r\n\r\n"
        << body;
    std::string raw = oss.str();
    send(c, raw.data(), static_cast<int>(raw.size()), 0);
}

fs::path ResolveUiDir(const fs::path& exeDir) {
    std::vector<fs::path> candidates = {
        exeDir / "ui",
        exeDir / "../ui",
        exeDir / "../../client/ui",
        fs::current_path() / "client/ui",
        fs::current_path() / "ui"
    };
    for (const auto& p : candidates) {
        if (fs::exists(p / "index.html")) return fs::weakly_canonical(p);
    }
    return exeDir / "ui";
}

struct LauncherRuntime {
    std::mutex stateMutex;
    std::mutex launchMutex;
    LauncherConfig cfg;
    std::string cfgPath;
    fs::path exeDir;
    fs::path uiDir;
    std::vector<std::string> logs;

    std::atomic<bool> running{true};
    std::atomic<bool> gtaPreloading{false};
    std::atomic<bool> gtaPreloaded{false};
    std::atomic<bool> gtaEmbedded{false};
    std::atomic<bool> wantEmbed{false};
    std::atomic<bool> splashDone{false};
    std::atomic<bool> restartingGta{false};
    std::atomic<DWORD> gtaPid{0};
    std::string connectTitle;
    std::string bootedCacheDir;
    std::string bootedAddonSig;
    HANDLE hGtaProcess = nullptr;
    HWND launcherHwnd = nullptr;
    HWND gtaHwnd = nullptr;
    HANDLE hConnectEvent = nullptr;

    // WebView2 UI host state (main UI thread only)
    HMODULE webViewDll = nullptr;
    ICoreWebView2Environment* wvEnv = nullptr;
    ICoreWebView2Controller* wvController = nullptr;
    ICoreWebView2* wvWebView = nullptr;
    bool usingExternalEdgeFallback = false;
    std::string launchUrl;

    bool IsTrackedGtaAlive() {
        if (!hGtaProcess) return false;
        if (WaitForSingleObject(hGtaProcess, 0) == WAIT_TIMEOUT) return true;
        CloseHandle(hGtaProcess);
        hGtaProcess = nullptr;
        gtaPid.store(0);
        gtaPreloaded.store(false);
        return false;
    }

    void AppendLog(const std::string& msg) {
        std::lock_guard<std::mutex> lk(stateMutex);
        logs.push_back(msg);
        if (logs.size() > 200) logs.erase(logs.begin());
    }
};

LauncherRuntime* g_rt = nullptr;

void UpdateWebViewBounds() {
    if (!g_rt || !g_rt->launcherHwnd) return;
    RECT rc{};
    GetClientRect(g_rt->launcherHwnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    if (g_rt->gtaEmbedded.load() && g_rt->gtaHwnd && IsWindow(g_rt->gtaHwnd)) {
        SetWindowPos(g_rt->gtaHwnd, nullptr, 0, 0, w, h, SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    } else if (g_rt->wvController) {
        g_rt->wvController->put_Bounds(rc);
    }
}

void FocusEmbeddedGta() {
    if (!g_rt || !g_rt->gtaEmbedded.load() || !g_rt->gtaHwnd || !IsWindow(g_rt->gtaHwnd)) return;
    DWORD curTid = GetCurrentThreadId();
    DWORD gtaTid = GetWindowThreadProcessId(g_rt->gtaHwnd, nullptr);
    bool attached = gtaTid && gtaTid != curTid && AttachThreadInput(curTid, gtaTid, TRUE);
    SetFocus(g_rt->gtaHwnd);
    if (attached) AttachThreadInput(curTid, gtaTid, FALSE);
}

std::string TrimStr(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string ToLowerStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string ExtractFirstToken(const std::string& line, char extraDelim = '\0') {
    size_t i = 0;
    while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
    size_t start = i;
    while (i < line.size() && !std::isspace(static_cast<unsigned char>(line[i])) && line[i] != extraDelim) ++i;
    return line.substr(start, i - start);
}

void EnsureBackupFile(const fs::path& filePath) {
    std::error_code ec;
    fs::path bak = filePath;
    bak += ".bak_fourm";
    if (!fs::exists(bak, ec) && fs::exists(filePath, ec)) {
        fs::copy_file(filePath, bak, fs::copy_options::none, ec);
    }
}

// FiveM-style Content-Addressable Storage (CAS): shared across ALL servers under cache/priv/<xx>/<hash>.
// No readable filenames or extensions (.lua, .html, .wft, .wtd) exist in cache/priv/.
fs::path PrivBlobPath(const fs::path& cacheBase, uint64_t hash) {
    char shard[4] = {};
    char name[20] = {};
    std::snprintf(shard, sizeof(shard), "%02x", static_cast<unsigned>((hash >> 56) & 0xFFu));
    std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(hash));
    return cacheBase / "priv" / shard / name;
}

bool WritePrivBlobAtomic(const fs::path& cacheBase, uint64_t expectedHash, const std::string& bytes) {
    std::error_code ec;
    fs::path unconf = cacheBase / "priv" / "unconfirmed";
    fs::create_directories(unconf, ec);
    char name[24] = {};
    std::snprintf(name, sizeof(name), "%016llx.tmp", static_cast<unsigned long long>(expectedHash));
    fs::path tmp = unconf / name;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) return false;
    }
    fs::path finalPath = PrivBlobPath(cacheBase, expectedHash);
    fs::create_directories(finalPath.parent_path(), ec);
    fs::rename(tmp, finalPath, ec);
    if (ec) {
        fs::remove(finalPath, ec);
        ec.clear();
        fs::rename(tmp, finalPath, ec);
    }
    return !ec;
}

bool EnsureHardLinkOrCopy(const fs::path& linkPath, const fs::path& targetPath) {
    std::error_code ec;
    fs::create_directories(linkPath.parent_path(), ec);
    if (fs::exists(linkPath, ec)) fs::remove(linkPath, ec);
    if (CreateHardLinkW(linkPath.c_str(), targetPath.c_str(), nullptr)) return true;
    fs::copy_file(targetPath, linkPath, fs::copy_options::overwrite_existing, ec);
    return !ec;
}

void BuildAddonStreamingFromCache(const std::string& gtaPath, const fs::path& cacheRoot, LauncherRuntime& rt) {
    std::error_code ec;
    if (gtaPath.empty() || !fs::exists(cacheRoot, ec) || !fs::is_directory(cacheRoot, ec)) return;

    // NEVER write into GTA IV's game folder: read stock baselines read-only from GTA IV,
    // and write all merged metadata + fourm_addons.img strictly into FourM's client cache!
    fs::path stockDataDir = fs::path(gtaPath) / "common" / "data";
    fs::path stockIde = stockDataDir / "vehicles.ide";
    fs::path stockHandling = stockDataDir / "handling.dat";
    fs::path stockCarcols = stockDataDir / "carcols.dat";

    fs::path mergedDir = cacheRoot / "_fourm_merged";
    fs::create_directories(mergedDir, ec);
    fs::path vehiclesIdePath = mergedDir / "vehicles.ide";
    fs::path handlingPath = mergedDir / "handling.dat";
    fs::path carcolsPath = mergedDir / "carcols.dat";
    fs::path imgOutPath = mergedDir / "fourm_addons.img";
    fs::path sigPath = mergedDir / "fourm_addons.sig";

    if (!fs::exists(stockIde, ec) || !fs::exists(stockHandling, ec) || !fs::exists(stockCarcols, ec)) {
        return;
    }

    // Collect CitizenIV-style addon metadata + RSC5 .wft/.wtd stream assets across cached resources.
    std::vector<std::pair<std::string, std::string>> ideEntries;
    std::vector<std::pair<std::string, std::string>> handlingEntries;
    std::vector<std::pair<std::string, std::string>> carcolsEntries;
    std::map<std::string, fs::path> streamAssets;

    auto readAllText = [](const fs::path& p) -> std::string {
        std::ifstream f(p, std::ios::binary);
        if (!f.is_open()) return {};
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };

    // Collect unique resource names from packs/*.fpack, loose folders, and resources_manifest.json
    std::set<std::string> resNames;
    fs::path packsDir = cacheRoot / "packs";
    if (fs::is_directory(packsDir, ec)) {
        for (const auto& pe : fs::directory_iterator(packsDir, ec)) {
            if (!pe.is_regular_file(ec)) continue;
            if (ToLowerStr(pe.path().extension().string()) == ".fpack") {
                resNames.insert(pe.path().stem().string());
            }
        }
    }
    for (const auto& resEntry : fs::directory_iterator(cacheRoot, ec)) {
        if (!resEntry.is_directory(ec)) continue;
        std::string rn = resEntry.path().filename().string();
        if (rn != "packs" && rn != "_fourm_merged") resNames.insert(rn);
    }

    // Map any .wft/.wtd stored in FiveM-style shared CAS (cache/priv/<xx>/<hash>) via resources_manifest.json
    fs::path cacheBase = cacheRoot.parent_path();
    fs::path manifestPath = cacheRoot / "resources_manifest.json";
    if (fs::is_regular_file(manifestPath, ec)) {
        try {
            nlohmann::json resArr = nlohmann::json::parse(readAllText(manifestPath));
            if (resArr.is_array()) {
                for (const auto& ro : resArr) {
                    if (!ro.contains("files") || !ro["files"].is_array()) continue;
                    for (const auto& fo : ro["files"]) {
                        std::string rel = fo.value("path", "");
                        uint64_t fh = fo.value("hash", uint64_t(0));
                        if (rel.empty() || fh == 0) continue;
                        std::string ext = ToLowerStr(fs::path(rel).extension().string());
                        if (ext != ".wft" && ext != ".wtd") continue;
                        fs::path blob = PrivBlobPath(cacheBase, fh);
                        if (fs::is_regular_file(blob, ec)) {
                            streamAssets[ToLowerStr(fs::path(rel).filename().string())] = blob;
                        }
                    }
                }
            }
        } catch (...) {}
    }

    for (const auto& resName : resNames) {
        fs::path resDir = cacheRoot / resName;

        // Read metadata from encrypted FPK1 pack in memory first, falling back to loose files.
        std::map<std::string, std::string> packMeta;
        fs::path packPath = cacheRoot / "packs" / (resName + ".fpack");
        if (fs::is_regular_file(packPath, ec)) {
            std::vector<fourm::pack::PackInputEntry> pEntries;
            if (fourm::pack::ReadEncryptedPack(packPath, resName, pEntries)) {
                for (auto& pe : pEntries) {
                    std::string low = ToLowerStr(pe.relPath);
                    std::replace(low.begin(), low.end(), '\\', '/');
                    if (low == "vehicles.ide" || low == "handling.dat" || low == "carcols.dat") {
                        packMeta[low] = std::move(pe.data);
                    }
                }
            }
        }
        auto getMeta = [&](const std::string& fname) -> std::string {
            auto it = packMeta.find(fname);
            if (it != packMeta.end()) return it->second;
            fs::path fp = resDir / fname;
            return fs::exists(fp, ec) ? readAllText(fp) : std::string{};
        };

        // 1. vehicles.ide (lines between "cars" and "end")
        std::string ideText = getMeta("vehicles.ide");
        if (!ideText.empty()) {
            std::istringstream iss(ideText);
            std::string line;
            bool inCars = false;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                std::string t = TrimStr(line);
                if (t.empty() || t[0] == '#') continue;
                std::string low = ToLowerStr(t);
                if (low == "cars") { inCars = true; continue; }
                if (low == "end") { inCars = false; continue; }
                if (!inCars && t.find(',') == std::string::npos) continue;
                // Sanitize accidental double commas like "gang2d, gang2d, , car, ..." which break GTA IV's IDE parser.
                std::string cleaned;
                cleaned.reserve(t.size());
                for (size_t i = 0; i < t.size(); ++i) {
                    if (t[i] == ',') {
                        while (!cleaned.empty() && (cleaned.back() == ' ' || cleaned.back() == '\t')) cleaned.pop_back();
                        if (!cleaned.empty() && cleaned.back() == ',') continue;
                    }
                    cleaned.push_back(t[i]);
                }
                t = TrimStr(cleaned);
                if (t.empty() || t.find(',') == std::string::npos) continue;
                std::string key = ToLowerStr(ExtractFirstToken(t, ','));
                if (!key.empty()) ideEntries.emplace_back(key, t);
            }
        }

        // 2. handling.dat (vehicle lines starting with identifier followed by float mass)
        std::string handlingText = getMeta("handling.dat");
        if (!handlingText.empty()) {
            std::istringstream iss(handlingText);
            std::string line;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                std::string t = TrimStr(line);
                if (t.empty() || t[0] == ';' || t[0] == '#' || t[0] == '!' || t[0] == '$' || t[0] == '%' || t[0] == '^') continue;
                std::string key = ExtractFirstToken(t);
                if (key.empty() || !std::isalpha(static_cast<unsigned char>(key[0]))) continue;
                std::string rest = TrimStr(t.substr(key.size()));
                if (rest.empty() || (!std::isdigit(static_cast<unsigned char>(rest[0])) && rest[0] != '-')) continue;
                std::string upKey = key;
                for (char& c : upKey) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                handlingEntries.emplace_back(upKey, t);
            }
        }

        // 3. carcols.dat (lines inside "car" / "car3" ... "end")
        std::string carcolsText = getMeta("carcols.dat");
        if (!carcolsText.empty()) {
            std::istringstream iss(carcolsText);
            std::string line;
            bool inCar = false;
            while (std::getline(iss, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                std::string t = TrimStr(line);
                if (t.empty() || t[0] == '#') continue;
                std::string low = ToLowerStr(t);
                if (low == "car" || low == "car3" || low == "car4") { inCar = true; continue; }
                if (low == "col") { inCar = false; continue; }
                if (low == "end") { inCar = false; continue; }
                if (!inCar) continue;
                std::string key = ToLowerStr(ExtractFirstToken(t, ','));
                if (!key.empty()) carcolsEntries.emplace_back(key, t);
            }
        }

        // 4. stream/*.wft / *.wtd
        fs::path streamDir = resDir / "stream";
        if (fs::exists(streamDir, ec) && fs::is_directory(streamDir, ec)) {
            for (const auto& fe : fs::recursive_directory_iterator(streamDir, ec)) {
                if (!fe.is_regular_file(ec)) continue;
                std::string ext = ToLowerStr(fe.path().extension().string());
                if (ext != ".wft" && ext != ".wtd") continue;
                std::string fname = ToLowerStr(fe.path().filename().string());
                streamAssets[fname] = fe.path();
            }
        }
    }

    if (ideEntries.empty() && handlingEntries.empty() && carcolsEntries.empty() && streamAssets.empty()) {
        return;
    }

    auto writeText = [](const fs::path& p, const std::string& data) {
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        if (f.is_open()) f.write(data.data(), static_cast<std::streamsize>(data.size()));
    };

    // Merge handling.dat first so we know every valid handling ID before emitting vehicles.ide rows.
    int mergedHandling = 0;
    std::set<std::string> validHandlingIds;
    {
        std::string base = readAllText(stockHandling);
        std::set<std::string> existing;
        std::istringstream iss(base);
        std::string line;
        while (std::getline(iss, line)) {
            std::string t = TrimStr(line);
            if (!t.empty() && t[0] != ';' && t[0] != '!') {
                std::string k = ExtractFirstToken(t);
                for (char& c : k) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                existing.insert(k);
                validHandlingIds.insert(k);
            }
        }
        std::string toAdd;
        for (const auto& [k, v] : handlingEntries) {
            if (existing.insert(k).second) {
                toAdd += v + "\r\n";
                validHandlingIds.insert(k);
                ++mergedHandling;
            }
        }
        if (!toAdd.empty()) {
            size_t endPos = base.find("; >");
            if (endPos != std::string::npos) base.insert(endPos, toAdd);
            else base += "\r\n" + toAdd;
        }
        writeText(handlingPath, base);
    }

    // Merge vehicles.ide from stock GTA IV read-only into client cache (deduplicated & validated).
    int mergedIde = 0;
    {
        std::string base = readAllText(stockIde);
        std::set<std::string> existing;
        std::istringstream iss(base);
        std::string line;
        while (std::getline(iss, line)) {
            std::string t = TrimStr(line);
            if (!t.empty() && t[0] != '#') existing.insert(ToLowerStr(ExtractFirstToken(t, ',')));
        }
        std::string toAdd;
        for (const auto& [k, v] : ideEntries) {
            // Skip phantom CitizenIV lines with no .wft asset or missing handling ID (prevents NULL CHandlingData crashes).
            if (streamAssets.find(k + ".wft") == streamAssets.end()) continue;
            // Token 4 (0-indexed 3) is handlingName.
            std::vector<std::string> cols;
            std::istringstream vss(v);
            std::string tok;
            while (vss >> tok) {
                while (!tok.empty() && tok.back() == ',') tok.pop_back();
                while (!tok.empty() && tok.front() == ',') tok.erase(tok.begin());
                if (!tok.empty()) cols.push_back(tok);
                if (cols.size() >= 5) break;
            }
            if (cols.size() < 4) continue;
            std::string hUp = cols[3];
            for (char& c : hUp) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            if (validHandlingIds.find(hUp) == validHandlingIds.end()) continue;

            if (existing.insert(k).second) { toAdd += v + "\r\n"; ++mergedIde; }
        }
        if (!toAdd.empty()) {
            size_t endPos = base.rfind("\nend");
            if (endPos == std::string::npos) endPos = base.rfind("end");
            if (endPos != std::string::npos) {
                base.insert(endPos + (base[endPos] == '\n' ? 0 : 0), "\r\n" + toAdd);
            } else {
                base += "\r\n" + toAdd;
            }
        }
        writeText(vehiclesIdePath, base);
    }

    // Merge carcols.dat from stock GTA IV read-only into client cache (deduplicated by lowercase model name).
    int mergedCarcols = 0;
    {
        std::string base = readAllText(stockCarcols);
        std::set<std::string> existing;
        std::istringstream iss(base);
        std::string line;
        bool inCar = false;
        while (std::getline(iss, line)) {
            std::string t = TrimStr(line);
            std::string low = ToLowerStr(t);
            if (low == "car" || low == "car3" || low == "car4") { inCar = true; continue; }
            if (low == "end" || low == "col") { inCar = false; continue; }
            if (inCar && !t.empty() && t[0] != '#') existing.insert(ToLowerStr(ExtractFirstToken(t, ',')));
        }
        std::string toAdd;
        for (const auto& [k, v] : carcolsEntries) {
            if (existing.insert(k).second) { toAdd += v + "\r\n"; ++mergedCarcols; }
        }
        if (!toAdd.empty()) {
            size_t carPos = base.find("\ncar\n");
            if (carPos == std::string::npos) carPos = base.find("\ncar\r\n");
            if (carPos == std::string::npos) carPos = base.find("\ncar3\n");
            if (carPos == std::string::npos) carPos = base.find("\ncar3\r\n");
            size_t endPos = (carPos != std::string::npos) ? base.find("\nend", carPos) : std::string::npos;
            if (endPos != std::string::npos) base.insert(endPos + 1, toAdd);
            else base += "\r\n" + toAdd;
        }
        writeText(carcolsPath, base);
    }

    // Build unencrypted GTA IV IMG v3 archive pc\models\cdimages\fourm_addons.img for RSC5 assets.
    struct ImgAsset { std::string name; fs::path path; uint64_t size; uint32_t ver; uint32_t flags; };
    std::vector<ImgAsset> validAssets;
    std::ostringstream sigOss;
    for (const auto& [fname, fpath] : streamAssets) {
        std::ifstream f(fpath, std::ios::binary);
        if (!f.is_open()) continue;
        uint32_t hdr[3] = {};
        f.read(reinterpret_cast<char*>(hdr), 12);
        if (f.gcount() != 12 || hdr[0] != 0x05435352u) continue; // Only valid RSC5
        uint64_t sz = fs::file_size(fpath, ec);
        if (ec || sz == 0 || sz > 64ULL * 1024 * 1024) continue;
        validAssets.push_back({fname, fpath, sz, hdr[1] & 0xFFu, hdr[2]});
        sigOss << fname << ':' << sz << ':' << hdr[1] << ':' << hdr[2] << '\n';
    }

    std::string newSig = sigOss.str();
    std::string oldSig = fs::exists(sigPath, ec) ? readAllText(sigPath) : "";
    bool builtImg = false;
    if (!validAssets.empty() && (newSig != oldSig || !fs::exists(imgOutPath, ec))) {
        std::string namesBlob;
        for (const auto& a : validAssets) { namesBlob += a.name; namesBlob.push_back('\0'); }
        uint32_t tocSize = static_cast<uint32_t>(validAssets.size() * 16 + namesBlob.size());
        uint32_t headerAndToc = 20u + tocSize;
        uint32_t dataStartSector = (headerAndToc + 2047u) / 2048u;
        uint32_t curSector = dataStartSector;

        struct ImgHdr { uint32_t magic, ver, count, tocSize; uint16_t entrySize, flags; };
        struct ImgEnt { uint32_t flags, resType, offsetSector; uint16_t blocks, padField; };
        ImgHdr imgHdr{0xA94E2A52u, 3u, static_cast<uint32_t>(validAssets.size()), tocSize, 16u, 0u};
        std::vector<ImgEnt> entries;
        entries.reserve(validAssets.size());
        for (const auto& a : validAssets) {
            uint32_t sectors = static_cast<uint32_t>((a.size + 2047ULL) / 2048ULL);
            uint32_t padBytes = sectors * 2048u - static_cast<uint32_t>(a.size);
            entries.push_back({a.flags, a.ver, curSector, static_cast<uint16_t>(sectors), static_cast<uint16_t>((padBytes & 0x07FFu) | 0x2000u)});
            curSector += sectors;
        }

        fs::path tmpImg = imgOutPath; tmpImg += ".tmp";
        std::ofstream out(tmpImg, std::ios::binary | std::ios::trunc);
        if (out.is_open()) {
            out.write(reinterpret_cast<const char*>(&imgHdr), sizeof(imgHdr));
            out.write(reinterpret_cast<const char*>(entries.data()), static_cast<std::streamsize>(entries.size() * sizeof(ImgEnt)));
            out.write(namesBlob.data(), static_cast<std::streamsize>(namesBlob.size()));
            uint64_t pos = static_cast<uint64_t>(out.tellp());
            uint64_t target = static_cast<uint64_t>(dataStartSector) * 2048ULL;
            if (pos < target) {
                std::string pad(static_cast<size_t>(target - pos), '\0');
                out.write(pad.data(), static_cast<std::streamsize>(pad.size()));
            }
            std::vector<char> buf(65536);
            for (const auto& a : validAssets) {
                std::ifstream in(a.path, std::ios::binary);
                while (in.good()) {
                    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                    std::streamsize got = in.gcount();
                    if (got > 0) out.write(buf.data(), got);
                }
                uint32_t sectors = static_cast<uint32_t>((a.size + 2047ULL) / 2048ULL);
                uint32_t padBytes = sectors * 2048u - static_cast<uint32_t>(a.size);
                if (padBytes > 0) {
                    std::string pad(padBytes, '\0');
                    out.write(pad.data(), static_cast<std::streamsize>(pad.size()));
                }
            }
            out.close();
            fs::rename(tmpImg, imgOutPath, ec);
            if (!ec) {
                writeText(sigPath, newSig);
                builtImg = true;
            }
        }
    }

    // Write merged images.txt strictly inside client cache (mounts fourm_addons.img via FourMClient virtual redirect).
    if (!validAssets.empty()) {
        fs::path stockImgTxt = stockDataDir / "images.txt";
        fs::path mergedImgTxt = mergedDir / "images.txt";
        if (fs::exists(stockImgTxt, ec)) {
            std::string imgTxt = readAllText(stockImgTxt);
            if (imgTxt.find("fourm_addons") == std::string::npos) {
                std::string anchor = "platformimg:/models/cdimages/vehicles\t0";
                size_t p = imgTxt.find(anchor);
                if (p != std::string::npos) {
                    imgTxt.insert(p + anchor.size(), "\r\nplatformimg:/models/cdimages/fourm_addons\t0");
                }
            }
            writeText(mergedImgTxt, imgTxt);
        }
    }

    // Once packed inside _fourm_merged/fourm_addons.img, remove loose .wft/.wtd copies so client cache stays clean.
    if (!validAssets.empty() && fs::exists(imgOutPath, ec) && fs::file_size(imgOutPath, ec) > 0) {
        size_t cleaned = 0;
        for (const auto& a : validAssets) {
            // Never delete shared CAS blobs under cache/priv/; only clean loose files inside cache/<server>/<res>/stream/.
            std::string pStr = a.path.string();
            if (pStr.find("\\priv\\") != std::string::npos || pStr.find("/priv/") != std::string::npos) continue;
            std::error_code rec;
            if (fs::exists(a.path, rec) && fs::remove(a.path, rec)) {
                ++cleaned;
            }
        }
        // Remove now-empty stream/ and resource folders (leave packs/ and _fourm_merged/ untouched).
        for (const auto& resEntry : fs::directory_iterator(cacheRoot, ec)) {
            if (!resEntry.is_directory(ec)) continue;
            std::string rname = resEntry.path().filename().string();
            if (rname == "packs" || rname == "_fourm_merged") continue;
            std::error_code dec;
            fs::path sdir = resEntry.path() / "stream";
            if (fs::is_directory(sdir, dec) && fs::is_empty(sdir, dec)) fs::remove(sdir, dec);
            if (fs::is_empty(resEntry.path(), dec)) fs::remove(resEntry.path(), dec);
        }
        if (cleaned > 0) {
            rt.AppendLog("[AddonStream] Packed & cleaned " + std::to_string(cleaned) + " loose .wft/.wtd files from client cache");
        }
    }

    rt.AppendLog("[AddonStream] Cached in " + mergedDir.string() +
                 " (GTA IV untouched) ide=" + std::to_string(mergedIde) +
                 " handling=" + std::to_string(mergedHandling) +
                 " carcols=" + std::to_string(mergedCarcols) +
                 " imgAssets=" + std::to_string(validAssets.size()) +
                 (builtImg ? " (rebuilt fourm_addons.img)" : " (cached)"));
}

bool LaunchInjectorCaptureGta(const GtaInstallInfo& gta, const fs::path& exeDir, bool hidden, DWORD& outPid, bool& outNeedsElevation, std::string& outErr) {
    fs::path inj = fs::exists(exeDir / "FourMInjector.exe") ? (exeDir / "FourMInjector.exe") : (exeDir / "../x86/FourMInjector.exe");
    fs::path dll = fs::exists(exeDir / "FourMClient.dll") ? (exeDir / "FourMClient.dll") : (exeDir / "../x86/FourMClient.dll");
    if (!fs::exists(inj) || !fs::exists(dll)) {
        outErr = "FourMInjector.exe or FourMClient.dll missing";
        return false;
    }

    std::set<DWORD> beforePids = FindAllGtaPids();
    std::string cmdLine = "\"" + inj.string() + "\" \"" + gta.exePath + "\" \"" + dll.string() + "\" \"" + gta.path + "\"";
    if (hidden) cmdLine += " --hidden";

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(nullptr, cmdLine.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, gta.path.c_str(), &si, &pi)) {
        outErr = "Failed to start FourMInjector.exe (err=" + std::to_string(GetLastError()) + ")";
        return false;
    }

    WaitForSingleObject(pi.hProcess, 15000);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (exitCode == 3) {
        outNeedsElevation = true;
        if (!hidden) {
            std::string args = "\"" + gta.exePath + "\" \"" + dll.string() + "\" \"" + gta.path + "\"";
            ShellExecuteA(nullptr, "runas", inj.string().c_str(), args.c_str(), gta.path.c_str(), SW_SHOWNORMAL);
            return true;
        }
        outErr = "GTA IV requires administrator elevation";
        return false;
    }
    if (exitCode != 0) {
        outErr = "FourMInjector.exe failed (code " + std::to_string(exitCode) + ")";
        return false;
    }

    for (int i = 0; i < 40; ++i) {
        for (DWORD pid : FindAllGtaPids()) {
            if (beforePids.find(pid) == beforePids.end()) {
                outPid = pid;
                return true;
            }
        }
        Sleep(50);
    }
    return true;
}

bool RunHiddenPowerShell(const std::wstring& script) {
    std::wstring cmd = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \"" + script + L"\"";
    STARTUPINFOW si{}; si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 180000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

nlohmann::json GetFusionFixStatus(const fs::path& exeDir, const std::string& gtaPath, bool enabledCfg) {
    std::error_code ec;
    fs::path modDir = exeDir / "mods" / "FusionFix";
    fs::path manifestPath = modDir / "installed_files.json";
    bool cached = fs::exists(modDir / "plugins" / "GTAIV.EFLC.FusionFix.asi", ec) ||
                  fs::exists(modDir / "GTAIV.EFLC.FusionFix.asi", ec);
    size_t fileCount = 0;
    bool activeInGta = false;
    if (fs::exists(manifestPath, ec)) {
        try {
            std::ifstream mf(manifestPath);
            auto j = nlohmann::json::parse(mf);
            if (j.is_array()) fileCount = j.size();
        } catch (...) {}
    }
    if (!gtaPath.empty()) {
        activeInGta = fs::exists(fs::path(gtaPath) / "plugins" / "GTAIV.EFLC.FusionFix.asi", ec);
    }
    return {
        {"installed", cached},
        {"enabled", cached && enabledCfg && activeInGta},
        {"fileCount", fileCount}
    };
}

bool UnstageFusionFixFromGta(const fs::path& exeDir, const std::string& gtaPath) {
    std::error_code ec;
    fs::path modDir = exeDir / "mods" / "FusionFix";
    fs::path manifestPath = modDir / "installed_files.json";
    if (!gtaPath.empty() && fs::exists(manifestPath, ec)) {
        try {
            std::ifstream mf(manifestPath);
            auto arr = nlohmann::json::parse(mf);
            if (arr.is_array()) {
                for (const auto& item : arr) {
                    if (!item.is_string()) continue;
                    std::string rel = item.get<std::string>();
                    if (rel.find("..") != std::string::npos) continue;
                    fs::path dst = fs::path(gtaPath) / rel;
                    fs::path bak = dst; bak += ".bak_ff";
                    if (fs::exists(dst, ec)) fs::remove(dst, ec);
                    if (fs::exists(bak, ec)) fs::rename(bak, dst, ec);
                }
            }
        } catch (...) {}
        fs::path upd = fs::path(gtaPath) / "update";
        if (fs::is_directory(upd, ec) && fs::is_empty(upd, ec)) fs::remove(upd, ec);
        fs::path plg = fs::path(gtaPath) / "plugins";
        if (fs::is_directory(plg, ec) && fs::is_empty(plg, ec)) fs::remove(plg, ec);
    }
    if (fs::exists(manifestPath, ec)) fs::remove(manifestPath, ec);
    return true;
}

bool StageFusionFixToGta(const fs::path& exeDir, const std::string& gtaPath, std::string& outErr) {
    std::error_code ec;
    if (gtaPath.empty() || !fs::is_directory(gtaPath, ec)) {
        outErr = "GTA IV directory not configured";
        return false;
    }
    fs::path modDir = exeDir / "mods" / "FusionFix";
    if (!fs::exists(modDir, ec)) {
        outErr = "FusionFix not downloaded";
        return false;
    }
    UnstageFusionFixFromGta(exeDir, gtaPath);

    nlohmann::json installedList = nlohmann::json::array();
    for (const auto& entry : fs::recursive_directory_iterator(modDir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        fs::path rel = fs::relative(entry.path(), modDir, ec);
        if (ec) continue;
        std::string relStr = rel.generic_string();
        if (relStr == "installed_files.json" || relStr == "FusionFix.zip") continue;
        fs::path dst = fs::path(gtaPath) / rel;
        fs::create_directories(dst.parent_path(), ec);
        if (fs::exists(dst, ec)) {
            fs::path bak = dst; bak += ".bak_ff";
            if (!fs::exists(bak, ec)) fs::copy_file(dst, bak, fs::copy_options::none, ec);
        }
        fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec);
        if (!ec) installedList.push_back(relStr);
    }
    std::ofstream mf((modDir / "installed_files.json").string(), std::ios::binary | std::ios::trunc);
    mf << installedList.dump(2);
    return !installedList.empty();
}

bool InstallFusionFixFromGitHub(const fs::path& exeDir, const std::string& gtaPath, std::string& outErr) {
    std::error_code ec;
    fs::path modDir = exeDir / "mods" / "FusionFix";
    fs::create_directories(modDir, ec);
    fs::path zipPath = modDir / "FusionFix.zip";
    std::wstring ps =
        L"$ErrorActionPreference='Stop';"
        L"[Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;"
        L"$url='https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix/releases/latest/download/GTAIV.EFLC.FusionFix.zip';"
        L"$zip='" + zipPath.wstring() + L"';"
        L"$dst='" + modDir.wstring() + L"';"
        L"Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing;"
        L"Expand-Archive -LiteralPath $zip -DestinationPath $dst -Force;";
    if (!RunHiddenPowerShell(ps)) {
        outErr = "Failed to download or extract GTAIV.EFLC.FusionFix.zip from GitHub";
        return false;
    }
    return StageFusionFixToGta(exeDir, gtaPath, outErr);
}

std::string ReadBootStreamKey(const fs::path& cacheDir) {
    if (cacheDir.empty()) return {};
    std::error_code ec;
    fs::path merged = cacheDir / "_fourm_merged";
    fs::path sigFile = merged / "fourm_addons.sig";
    fs::path ideFile = merged / "vehicles.ide";
    std::string key;
    if (fs::exists(sigFile, ec)) {
        std::ifstream sf(sigFile, std::ios::binary);
        key.assign((std::istreambuf_iterator<char>(sf)), std::istreambuf_iterator<char>());
    }
    uint64_t ideSz = fs::exists(ideFile, ec) ? fs::file_size(ideFile, ec) : 0;
    key += "|ide=" + std::to_string(ideSz);
    return key;
}

void StartPreloadThread() {
    if (!g_rt) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    if (!g_rt->running.load()) return;

    GtaInstallInfo gta;
    std::string nick;
    {
        std::lock_guard<std::mutex> lk(g_rt->stateMutex);
        gta = AutoDetectGtaIV(g_rt->cfg.gtaPath);
        nick = g_rt->cfg.nickname;
    }
    if (!gta.found || !gta.compatible) return;

    std::lock_guard<std::mutex> launchLk(g_rt->launchMutex);
    if (g_rt->IsTrackedGtaAlive() || !g_rt->running.load()) return;

    g_rt->gtaPreloading.store(true);
    g_rt->AppendLog("Preloading GTA IV in background...");

    std::string defaultCacheDir;
    {
        wchar_t selfBuf[MAX_PATH] = {};
        DWORD nSelf = GetModuleFileNameW(nullptr, selfBuf, MAX_PATH);
        fs::path cBase = (nSelf > 0 ? fs::path(selfBuf).parent_path() : fs::current_path()) / "cache";
        std::error_code ec;
        for (const auto& rec : g_rt->cfg.recents) {
            std::string safe = rec;
            for (char& ch : safe) if (ch == ':' || ch == '/' || ch == '\\') ch = '_';
            fs::path cand = cBase / safe;
            if (fs::is_directory(cand / "_fourm_merged", ec)) { defaultCacheDir = cand.string(); break; }
        }
        if (defaultCacheDir.empty() && fs::is_directory(cBase, ec)) {
            for (const auto& ent : fs::directory_iterator(cBase, ec)) {
                if (ent.is_directory(ec) && fs::is_directory(ent.path() / "_fourm_merged", ec)) {
                    defaultCacheDir = ent.path().string();
                    break;
                }
            }
        }
    }

    nlohmann::json preloadCfg = {
        {"host", "127.0.0.1"},
        {"port", 30120},
        {"nickname", nick},
        {"password", ""},
        {"cacheDir", defaultCacheDir},
        {"autoConnect", false},
        {"preloadMode", true}
    };
    {
        std::ofstream cf((fs::path(gta.path) / "fourm_connect.json").string());
        cf << preloadCfg.dump(2);
    }

    DWORD pid = 0;
    bool needsElev = false;
    std::string err;
    if (LaunchInjectorCaptureGta(gta, g_rt->exeDir, true, pid, needsElev, err) && pid != 0) {
        g_rt->gtaPid.store(pid);
        g_rt->hGtaProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
        // Let GTA IV initialize D3D9 & FourMClient.dll hooks
        for (int i = 0; i < 45 && g_rt->running.load(); ++i) {
            if (!g_rt->IsTrackedGtaAlive() || g_rt->wantEmbed.load() || g_rt->gtaEmbedded.load()) break;
            Sleep(100);
        }
        if (g_rt->IsTrackedGtaAlive()) {
            g_rt->gtaPreloaded.store(true);
            g_rt->AppendLog("GTA IV preloaded and ready (pid=" + std::to_string(pid) + ")");
        }
    } else if (!err.empty()) {
        g_rt->AppendLog("Background preload skipped: " + err);
    }
    g_rt->gtaPreloading.store(false);
}

void OpenExternalEdgeFallback(const std::string& url) {
    if (!g_rt || g_rt->usingExternalEdgeFallback) return;
    g_rt->usingExternalEdgeFallback = true;
    fs::path edgePath = "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe";
    if (!fs::exists(edgePath)) edgePath = "C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe";
    if (fs::exists(edgePath)) {
        std::string args = "--app=" + url + " --window-size=1280,820";
        ShellExecuteA(nullptr, "open", edgePath.string().c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    if (g_rt->launcherHwnd) ShowWindow(g_rt->launcherHwnd, SW_HIDE);
}

void InitLauncherWebView2(HWND hwnd, const fs::path& exeDir, const std::string& url) {
    g_rt->webViewDll = LoadLauncherWebViewDll();
    if (!g_rt->webViewDll) {
        OpenExternalEdgeFallback(url);
        return;
    }
    auto fnCreate = reinterpret_cast<CreateWebViewEnvFn>(
        GetProcAddress(g_rt->webViewDll, "CreateCoreWebView2EnvironmentWithOptions"));
    if (!fnCreate) {
        OpenExternalEdgeFallback(url);
        return;
    }

    std::wstring userData = (exeDir / "webview_launcher_data").wstring();
    std::error_code ec;
    fs::create_directories(userData, ec);

    auto* envHandler = new LauncherComHandler([hwnd, url](HRESULT hr, ICoreWebView2Environment* env) {
        if (FAILED(hr) || !env || !g_rt || !IsWindow(hwnd)) {
            OpenExternalEdgeFallback(url);
            return;
        }
        g_rt->wvEnv = env;
        g_rt->wvEnv->AddRef();

        auto* ctrlHandler = new LauncherCtrlHandler([hwnd, url](HRESULT chr, ICoreWebView2Controller* ctrl) {
            if (FAILED(chr) || !ctrl || !g_rt || !IsWindow(hwnd)) {
                OpenExternalEdgeFallback(url);
                return;
            }
            g_rt->wvController = ctrl;
            g_rt->wvController->AddRef();

            ICoreWebView2Controller2* ctrl2 = nullptr;
            if (SUCCEEDED(ctrl->QueryInterface(IID_ICoreWebView2Controller2_Local, reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                ctrl2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{255, 11, 15, 23});
                ctrl2->Release();
            }

            ctrl->get_CoreWebView2(&g_rt->wvWebView);
            UpdateWebViewBounds();
            ctrl->put_IsVisible(g_rt->wantEmbed.load() || g_rt->gtaEmbedded.load() ? FALSE : TRUE);
            if (g_rt->wvWebView) {
                g_rt->wvWebView->Navigate(Utf8ToWide(url).c_str());
            }
        });
        env->CreateCoreWebView2Controller(hwnd, ctrlHandler);
        ctrlHandler->Release();
    });

    HRESULT hr = fnCreate(false, 2, userData.c_str(), nullptr, envHandler);
    envHandler->Release();
    if (FAILED(hr)) {
        OpenExternalEdgeFallback(url);
    }
}

LRESULT CALLBACK LauncherWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            UpdateWebViewBounds();
            if (g_rt && g_rt->wvController && !g_rt->gtaEmbedded.load()) {
                g_rt->wvController->NotifyParentWindowPositionChanged();
            }
        }
        return 0;

    case WM_MOVE:
        if (g_rt && g_rt->wvController && !g_rt->gtaEmbedded.load()) {
            g_rt->wvController->NotifyParentWindowPositionChanged();
        }
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE && g_rt) {
            if (g_rt->gtaEmbedded.load()) {
                FocusEmbeddedGta();
            } else if (g_rt->wvController && !g_rt->wantEmbed.load()) {
                g_rt->wvController->MoveFocus(0);
            }
        }
        return 0;

    case WM_SETFOCUS:
        if (g_rt) {
            if (g_rt->gtaEmbedded.load()) {
                FocusEmbeddedGta();
            } else if (g_rt->wvController && !g_rt->wantEmbed.load()) {
                g_rt->wvController->MoveFocus(0);
            }
        }
        return 0;

    case WM_APP_ENTER_GAME:
        if (g_rt) {
            g_rt->wantEmbed.store(true);
            g_rt->gtaEmbedded.store(false);
            g_rt->gtaHwnd = nullptr;
            if (g_rt->wvController) {
                g_rt->wvController->put_IsVisible(FALSE);
            }
            if (g_rt->usingExternalEdgeFallback) {
                ShowWindow(hwnd, SW_SHOW);
            }
            std::string title;
            {
                std::lock_guard<std::mutex> lk(g_rt->stateMutex);
                title = "FOURM — GTA IV (" + g_rt->connectTitle + ")";
            }
            SetWindowTextW(hwnd, Utf8ToWide(title).c_str());
            SetTimer(hwnd, TIMER_EMBED_MONITOR, 100, nullptr);
        }
        return 0;

    case WM_APP_RESTORE_LAUNCHER:
        if (g_rt) {
            KillTimer(hwnd, TIMER_EMBED_MONITOR);
            g_rt->wantEmbed.store(false);
            g_rt->gtaEmbedded.store(false);
            g_rt->gtaPreloaded.store(false);
            g_rt->gtaPreloading.store(false);
            g_rt->gtaHwnd = nullptr;
            g_rt->gtaPid.store(0);
            if (g_rt->hGtaProcess) {
                CloseHandle(g_rt->hGtaProcess);
                g_rt->hGtaProcess = nullptr;
            }
            SetWindowTextW(hwnd, L"FOURM — GTA IV Multiplayer");
            if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
            if (!g_rt->usingExternalEdgeFallback) {
                ShowWindow(hwnd, SW_SHOW);
                SetForegroundWindow(hwnd);
                if (g_rt->wvController) {
                    UpdateWebViewBounds();
                    g_rt->wvController->put_IsVisible(TRUE);
                    g_rt->wvController->MoveFocus(0);
                }
            }
        }
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_EMBED_MONITOR && g_rt) {
            if (g_rt->hGtaProcess && WaitForSingleObject(g_rt->hGtaProcess, 0) == WAIT_OBJECT_0) {
                PostMessageW(hwnd, WM_APP_RESTORE_LAUNCHER, 0, 0);
                return 0;
            }
            auto applyEmbedChild = [&](HWND gta, bool firstAttach) {
                std::string mode;
                {
                    std::lock_guard<std::mutex> lk(g_rt->stateMutex);
                    mode = g_rt->cfg.displayMode;
                }
                if (mode == "fullscreen" || mode == "borderless") {
                    // Never trap GTA IV in a SetParent child window when fullscreen or borderless is selected;
                    // FourMClient.dll owns exact full-monitor WS_POPUP sizing via fourm_display.json + Hooked_Reset.
                    g_rt->gtaHwnd = gta;
                    g_rt->wantEmbed.store(false);
                    g_rt->gtaEmbedded.store(false);
                    int sw = (std::max)(640, GetSystemMetrics(SM_CXSCREEN));
                    int sh = (std::max)(480, GetSystemMetrics(SM_CYSCREEN));
                    if (GetParent(gta) != nullptr) SetParent(gta, nullptr);
                    SetWindowLongW(gta, GWL_STYLE, WS_POPUP | WS_VISIBLE);
                    SetWindowPos(gta, HWND_TOP, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
                    SetForegroundWindow(gta);
                    ShowWindow(hwnd, SW_MINIMIZE);
                    g_rt->AppendLog("Applied " + mode + " display mode (" + std::to_string(sw) + "x" + std::to_string(sh) + ")");
                    return;
                }
                RECT rc{};
                GetClientRect(hwnd, &rc);
                int cw = rc.right - rc.left;
                int ch = rc.bottom - rc.top;
                if (cw <= 0 || ch <= 0) return;

                LONG style = GetWindowLongW(gta, GWL_STYLE);
                LONG exStyle = GetWindowLongW(gta, GWL_EXSTYLE);
                LONG targetStyle = (style & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_POPUP))
                                   | WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS;
                LONG targetExStyle = exStyle & ~(WS_EX_WINDOWEDGE | WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_APPWINDOW | WS_EX_TOOLWINDOW);

                if (style != targetStyle) SetWindowLongW(gta, GWL_STYLE, targetStyle);
                if (exStyle != targetExStyle) SetWindowLongW(gta, GWL_EXSTYLE, targetExStyle);

                if (GetParent(gta) != hwnd) {
                    SetLastError(0);
                    SetParent(gta, hwnd);
                    DWORD spErr = GetLastError();
                    if (GetParent(gta) != hwnd && spErr == ERROR_ACCESS_DENIED) {
                        g_rt->gtaHwnd = gta;
                        g_rt->wantEmbed.store(false);
                        ShowWindowAsync(gta, SW_SHOW);
                        SetForegroundWindow(gta);
                        ShowWindow(hwnd, SW_MINIMIZE);
                        g_rt->AppendLog("GTA IV elevated; showing standalone game window");
                        return;
                    }
                }
                if (GetParent(gta) == hwnd) {
                    SetWindowPos(gta, HWND_TOP, 0, 0, cw, ch,
                                 SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
                    ShowWindowAsync(gta, SW_SHOW);
                    if (firstAttach) {
                        g_rt->gtaHwnd = gta;
                        g_rt->gtaEmbedded.store(true);
                        g_rt->wantEmbed.store(false);
                        SetForegroundWindow(hwnd);
                        FocusEmbeddedGta();
                        g_rt->AppendLog("Embedded GTA IV inside Launcher window");
                    }
                }
            };

            if (g_rt->wantEmbed.load() && !g_rt->gtaEmbedded.load()) {
                DWORD pid = g_rt->gtaPid.load();
                if (pid != 0) {
                    HWND gta = FindGtaWindowByPid(pid);
                    if (gta && IsWindow(gta)) {
                        applyEmbedChild(gta, true);
                    }
                }
            } else if (g_rt->gtaEmbedded.load() && g_rt->gtaHwnd && IsWindow(g_rt->gtaHwnd)) {
                HWND gta = g_rt->gtaHwnd;
                RECT prc{}, crc{};
                GetClientRect(hwnd, &prc);
                GetWindowRect(gta, &crc);
                POINT tl{crc.left, crc.top};
                ScreenToClient(hwnd, &tl);
                LONG st = GetWindowLongW(gta, GWL_STYLE);
                if (GetParent(gta) != hwnd ||
                    (st & (WS_CAPTION | WS_POPUP | WS_THICKFRAME)) != 0 ||
                    tl.x != 0 || tl.y != 0 ||
                    (crc.right - crc.left) != (prc.right - prc.left) ||
                    (crc.bottom - crc.top) != (prc.bottom - prc.top)) {
                    applyEmbedChild(gta, false);
                }
            }
        }
        return 0;

    case WM_CLOSE:
        if (g_rt) {
            if (g_rt->hGtaProcess && WaitForSingleObject(g_rt->hGtaProcess, 0) == WAIT_TIMEOUT) {
                if (g_rt->gtaHwnd && IsWindow(g_rt->gtaHwnd)) {
                    PostMessageW(g_rt->gtaHwnd, WM_CLOSE, 0, 0);
                    if (WaitForSingleObject(g_rt->hGtaProcess, 1500) == WAIT_TIMEOUT) {
                        TerminateProcess(g_rt->hGtaProcess, 0);
                    }
                } else {
                    TerminateProcess(g_rt->hGtaProcess, 0);
                }
            }
        }
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

struct SplashCtx {
    LauncherRuntime* rt = nullptr;
    Gdiplus::Bitmap* logo = nullptr;
    uint64_t startMs = 0;
    uint64_t gtaVisibleSinceMs = 0;
};

Gdiplus::Bitmap* LoadSplashLogoBitmap(IStream*& outStream) {
    outStream = nullptr;
    HMODULE mod = GetModuleHandleW(nullptr);
    if (!mod) return nullptr;
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
    if (!res) return nullptr;
    DWORD sz = SizeofResource(mod, res);
    HGLOBAL hg = LoadResource(mod, res);
    if (!hg || sz == 0) return nullptr;
    const void* ptr = LockResource(hg);
    if (!ptr) return nullptr;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, sz);
    if (!hMem) return nullptr;
    void* dst = GlobalLock(hMem);
    if (dst) {
        std::memcpy(dst, ptr, sz);
        GlobalUnlock(hMem);
    }
    if (FAILED(CreateStreamOnHGlobal(hMem, TRUE, &outStream)) || !outStream) {
        GlobalFree(hMem);
        return nullptr;
    }
    Gdiplus::Bitmap* bmp = Gdiplus::Bitmap::FromStream(outStream, FALSE);
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) {
        delete bmp;
        outStream->Release();
        outStream = nullptr;
        return nullptr;
    }
    return bmp;
}

LRESULT CALLBACK SplashWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<SplashCtx*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PAINT && ctx) {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        if (hdc) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            int w = rc.right - rc.left;
            int h = rc.bottom - rc.top;
            HDC mem = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
            HGDIOBJ oldBmp = SelectObject(mem, bmp);

            HBRUSH bg = CreateSolidBrush(RGB(18, 19, 22));
            FillRect(mem, &rc, bg);
            DeleteObject(bg);

            HPEN border = CreatePen(PS_SOLID, 1, RGB(40, 44, 54));
            HGDIOBJ oldPen = SelectObject(mem, border);
            HGDIOBJ oldBrush = SelectObject(mem, GetStockObject(NULL_BRUSH));
            Rectangle(mem, 0, 0, w, h);
            SelectObject(mem, oldBrush);
            SelectObject(mem, oldPen);
            DeleteObject(border);

            if (ctx->logo && ctx->logo->GetWidth() > 0 && ctx->logo->GetHeight() > 0) {
                Gdiplus::Graphics gr(mem);
                gr.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                gr.SetSmoothingMode(Gdiplus::SmoothingModeHighQuality);
                int targetW = std::clamp((w * 28) / 100, 190, 420);
                int targetH = static_cast<int>(
                    static_cast<double>(targetW) * ctx->logo->GetHeight() / ctx->logo->GetWidth());
                int x = (w - targetW) / 2;
                int y = (h - targetH) / 2 - 14;
                gr.DrawImage(ctx->logo, x, y, targetW, targetH);
            }

            HFONT fnt = CreateFontW(15, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE,
                                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HGDIOBJ oldFnt = SelectObject(mem, fnt);
            SetBkMode(mem, TRANSPARENT);
            SetTextColor(mem, RGB(156, 163, 175));
            RECT trc{0, h - 54, w, h - 22};
            DrawTextW(mem, L"Starting FOURM\u2026", -1, &trc, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(mem, oldFnt);
            DeleteObject(fnt);

            BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_TIMER && wParam == 1 && ctx && ctx->rt) {
        uint64_t now = GetTickCount64();
        bool close = !ctx->rt->running.load() || ctx->rt->splashDone.load() || (now - ctx->startMs >= 14000);
        if (!close) {
            DWORD pid = ctx->rt->gtaPid.load();
            if (pid != 0) {
                HWND gWnd = FindGtaWindowByPid(pid);
                if (gWnd && IsWindowVisible(gWnd)) {
                    if (ctx->gtaVisibleSinceMs == 0) ctx->gtaVisibleSinceMs = now;
                    else if (now - ctx->gtaVisibleSinceMs >= 650) close = true;
                }
            }
        }
        if (close) {
            KillTimer(hwnd, 1);
            DestroyWindow(hwnd);
        }
        return 0;
    }
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int main(int argc, char** argv) {
    EnableLauncherDpiAwareness();
    fourm::UdpSocket::InitPlatform();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    char exeBuf[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exeBuf, MAX_PATH);
    fs::path exeDir = fs::path(exeBuf).parent_path();
    fs::path uiDir = ResolveUiDir(exeDir);
    std::string cfgPath = (exeDir / "launcher_config.json").string();

    LauncherConfig cfg;
    LoadConfig(cfgPath, cfg);

    if (argc >= 2 && std::string(argv[1]) == "--headless-check") {
        auto gta = AutoDetectGtaIV(cfg.gtaPath);
        auto probe = ProbeHttpServer("127.0.0.1:30120");
        nlohmann::json report;
        report["uiFound"] = fs::exists(uiDir / "index.html");
        report["uiDir"] = uiDir.string();
        report["gtaFound"] = gta.found;
        report["gtaCompatible"] = gta.compatible;
        report["gtaVersion"] = gta.version;
        report["localServerProbe"] = probe;
        std::cout << report.dump(2) << "\n";
        CoUninitialize();
        fourm::UdpSocket::ShutdownPlatform();
        return report["uiFound"].get<bool>() ? 0 : 1;
    }

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET) {
        CoUninitialize();
        fourm::UdpSocket::ShutdownPlatform();
        return 1;
    }

    uint16_t boundPort = 30890;
    bool bound = false;
    for (uint16_t p = 30890; p < 30910; ++p) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(p);
        if (bind(listenSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 && listen(listenSock, 16) == 0) {
            boundPort = p;
            bound = true;
            break;
        }
    }
    if (!bound) {
        closesocket(listenSock);
        CoUninitialize();
        fourm::UdpSocket::ShutdownPlatform();
        return 1;
    }

    std::string url = "http://127.0.0.1:" + std::to_string(boundPort) + "/?ingame=1";
    std::cout << "FourM Launcher HTTP API listening at " << url << "\n";

    LauncherRuntime rt;
    g_rt = &rt;
    rt.cfg = cfg;
    rt.cfgPath = cfgPath;
    rt.exeDir = exeDir;
    rt.uiDir = uiDir;
    rt.launchUrl = url;
    rt.logs.push_back("FourM in-game launcher started at " + url);
    rt.hConnectEvent = CreateEventW(nullptr, TRUE, FALSE, L"Local\\FourMConnectNow");

    std::mutex syncMutex;
    struct SyncProgressState {
        bool active = false;
        bool done = false;
        bool ok = false;
        int totalFiles = 0;
        int doneFiles = 0;
        int downloaded = 0;
        int cached = 0;
        std::string currentResource;
        std::string currentFile;
        std::string cacheDir;
        std::string error;
    } syncState;
    std::thread syncThread;

    // FiveM/CitizenIV mode: show an immediate matte-black FM splash sized to GTA IV's settings until GTA IV + WebView2 UI take over.
    std::thread splashThread;
    {
        auto gtaPre = AutoDetectGtaIV(rt.cfg.gtaPath);
        if (gtaPre.found && gtaPre.compatible) {
            int splashW = 0, splashH = 0, splashX = -1, splashY = -1;
            ResolveConfiguredGtaSize(gtaPre.path, rt.cfg, splashW, splashH, splashX, splashY);
            splashThread = std::thread([&rt, splashW, splashH, splashX, splashY]() {
                Gdiplus::GdiplusStartupInput gsi;
                ULONG_PTR gpToken = 0;
                if (Gdiplus::GdiplusStartup(&gpToken, &gsi, nullptr) != Gdiplus::Ok) return;

                IStream* logoStream = nullptr;
                SplashCtx sctx{};
                sctx.rt = &rt;
                sctx.logo = LoadSplashLogoBitmap(logoStream);
                sctx.startMs = GetTickCount64();

                HINSTANCE hInst = GetModuleHandleW(nullptr);
                WNDCLASSEXW wc{};
                wc.cbSize = sizeof(wc);
                wc.lpfnWndProc = SplashWndProc;
                wc.hInstance = hInst;
                wc.hCursor = LoadCursorA(nullptr, IDC_APPSTARTING);
                wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 48, 48, LR_SHARED));
                wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_SHARED));
                wc.lpszClassName = L"FourMLauncherSplashClass";
                RegisterClassExW(&wc);

                int screenW = (std::max)(640, GetSystemMetrics(SM_CXSCREEN));
                int screenH = (std::max)(480, GetSystemMetrics(SM_CYSCREEN));
                RECT workArea{};
                SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
                int sw = workArea.right - workArea.left;
                int sh = workArea.bottom - workArea.top;
                int ww = std::clamp(splashW, 320, screenW);
                int wh = std::clamp(splashH, 240, screenH);
                const bool fullMonitor = (rt.cfg.displayMode == "fullscreen" || rt.cfg.displayMode == "borderless") ||
                                         (ww >= screenW && wh >= screenH);
                int wx = fullMonitor ? 0
                       : (splashX >= 0 && splashX + ww <= screenW + 16 ? splashX : workArea.left + (sw - ww) / 2);
                int wy = fullMonitor ? 0
                       : (splashY >= 0 && splashY + wh <= screenH + 16 ? splashY : workArea.top + (sh - wh) / 2);
                if (fullMonitor) { ww = screenW; wh = screenH; }

                HWND splashHwnd = CreateWindowExW(
                    WS_EX_APPWINDOW | (fullMonitor ? WS_EX_TOPMOST : 0),
                    L"FourMLauncherSplashClass", L"FOURM",
                    WS_POPUP | WS_VISIBLE,
                    wx, wy, ww, wh,
                    nullptr, nullptr, hInst, &sctx);
                if (splashHwnd) {
                    if (!fullMonitor) {
                        if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
                            using DwmSetAttrFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
                            if (auto fn = reinterpret_cast<DwmSetAttrFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) {
                                int corner = 2; // DWMWCP_ROUND
                                fn(splashHwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
                            }
                            FreeLibrary(dwm);
                        }
                    }
                    SetTimer(splashHwnd, 1, 80, nullptr);
                    MSG msg{};
                    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                }
                if (sctx.logo) delete sctx.logo;
                if (logoStream) logoStream->Release();
                Gdiplus::GdiplusShutdown(gpToken);
            });
        }
    }

    // FiveM/CitizenIV mode: launch GTA IV visibly and host the Launcher UI directly inside GTA IV's WebView2 NUI overlay.
    bool launchedGame = false;
    {
        auto gta = AutoDetectGtaIV(rt.cfg.gtaPath);
        if (gta.found && gta.compatible) {
            std::string defaultCacheDir;
            {
                fs::path cBase = exeDir / "cache";
                std::error_code ec;
                for (const auto& rec : rt.cfg.recents) {
                    std::string safe = rec;
                    for (char& ch : safe) if (ch == ':' || ch == '/' || ch == '\\') ch = '_';
                    fs::path cand = cBase / safe;
                    if (fs::is_directory(cand / "_fourm_merged", ec)) { defaultCacheDir = cand.string(); break; }
                }
                if (defaultCacheDir.empty() && fs::is_directory(cBase, ec)) {
                    for (const auto& ent : fs::directory_iterator(cBase, ec)) {
                        if (ent.is_directory(ec) && fs::is_directory(ent.path() / "_fourm_merged", ec)) {
                            defaultCacheDir = ent.path().string();
                            break;
                        }
                    }
                }
            }
            nlohmann::json initCfg = {
                {"host", "127.0.0.1"},
                {"port", 30120},
                {"nickname", rt.cfg.nickname},
                {"password", ""},
                {"cacheDir", defaultCacheDir},
                {"autoConnect", false},
                {"preloadMode", true},
                {"launcherUiUrl", url}
            };
            {
                std::ofstream cf((fs::path(gta.path) / "fourm_connect.json").string());
                cf << initCfg.dump(2);
            }
            DWORD pid = 0;
            bool needsElev = false;
            std::string errMsg;
            if (LaunchInjectorCaptureGta(gta, exeDir, false, pid, needsElev, errMsg)) {
                launchedGame = true;
                rt.bootedCacheDir = defaultCacheDir;
                rt.bootedAddonSig = ReadBootStreamKey(defaultCacheDir);
                if (pid != 0) {
                    rt.gtaPid.store(pid);
                    rt.hGtaProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
                    rt.gtaPreloaded.store(true);
                    rt.AppendLog("Launched GTA IV with in-game Launcher UI (pid=" + std::to_string(pid) + ")");
                } else {
                    rt.AppendLog("Launched GTA IV with elevation; waiting for game session");
                }
            } else {
                rt.AppendLog("GTA IV auto-launch skipped: " + errMsg);
            }
        }
    }
    if (!launchedGame) {
        // Fallback if GTA IV folder is not configured yet so the user can still open Settings.
        OpenExternalEdgeFallback("http://127.0.0.1:" + std::to_string(boundPort) + "/");
    }

    std::thread watchThread([&]() {
        uint64_t nextGeoSyncMs = 0;
        while (rt.running.load()) {
            bool exitedUnexpectedly = false;
            {
                std::unique_lock<std::mutex> lk(rt.launchMutex, std::try_to_lock);
                if (lk.owns_lock() && rt.hGtaProcess && !rt.restartingGta.load() &&
                    WaitForSingleObject(rt.hGtaProcess, 0) == WAIT_OBJECT_0) {
                    exitedUnexpectedly = true;
                }
            }
            if (exitedUnexpectedly) {
                rt.running.store(false);
                closesocket(listenSock);
                break;
            }
            uint64_t nowMs = GetTickCount64();
            DWORD pid = rt.gtaPid.load();
            if (pid != 0 && nowMs >= nextGeoSyncMs) {
                nextGeoSyncMs = nowMs + 1200;
                HWND gWnd = FindGtaWindowByPid(pid);
                if (gWnd && IsWindowVisible(gWnd) && !IsIconic(gWnd)) {
                    RECT wrc{};
                    if (GetWindowRect(gWnd, &wrc)) {
                        int gw = wrc.right - wrc.left;
                        int gh = wrc.bottom - wrc.top;
                        if (gw >= 320 && gh >= 240) {
                            std::lock_guard<std::mutex> lk(rt.stateMutex);
                            if (rt.cfg.lastGtaWidth != gw || rt.cfg.lastGtaHeight != gh ||
                                rt.cfg.lastGtaX != wrc.left || rt.cfg.lastGtaY != wrc.top) {
                                rt.cfg.lastGtaWidth = gw;
                                rt.cfg.lastGtaHeight = gh;
                                rt.cfg.lastGtaX = static_cast<int>(wrc.left);
                                rt.cfg.lastGtaY = static_cast<int>(wrc.top);
                                SaveConfig(rt.cfgPath, rt.cfg);
                            }
                        }
                    }
                }
            }
            Sleep(350);
        }
    });

    while (rt.running.load()) {
        SOCKET c = accept(listenSock, nullptr, nullptr);
        if (c == INVALID_SOCKET) break;

        char reqBuf[8192] = {};
        int r = recv(c, reqBuf, sizeof(reqBuf) - 1, 0);
        if (r > 0) {
            std::string raw(reqBuf, r);
            std::istringstream iss(raw);
            std::string method, rawPath;
            iss >> method >> rawPath;
            auto qPos = rawPath.find('?');
            std::string path = (qPos != std::string::npos) ? rawPath.substr(0, qPos) : rawPath;

            std::string body;
            auto bodyPos = raw.find("\r\n\r\n");
            if (bodyPos != std::string::npos) body = raw.substr(bodyPos + 4);

            if (path == "/api/status") {
                std::lock_guard<std::mutex> lk(rt.stateMutex);
                auto gta = AutoDetectGtaIV(rt.cfg.gtaPath);
                nlohmann::json j;
                j["nickname"] = rt.cfg.nickname;
                j["gtaPath"] = gta.path;
                j["gtaFound"] = gta.found;
                j["gtaCompatible"] = gta.compatible;
                j["gtaVersion"] = gta.version;
                j["gtaStatus"] = gta.statusMessage;
                j["gtaPreloading"] = rt.gtaPreloading.load();
                j["gtaPreloaded"] = rt.gtaPreloaded.load();
                j["gtaEmbedded"] = rt.gtaEmbedded.load();
                j["favorites"] = rt.cfg.favorites;
                j["recents"] = rt.cfg.recents;
                j["width"] = rt.cfg.lastGtaWidth > 0 ? rt.cfg.lastGtaWidth : 1280;
                j["height"] = rt.cfg.lastGtaHeight > 0 ? rt.cfg.lastGtaHeight : 720;
                j["discordRpc"] = rt.cfg.discordRpc;
                j["discordShowChar"] = rt.cfg.discordShowChar;
                j["crashUploadConsent"] = rt.cfg.crashUploadConsent;
                j["displayMode"] = rt.cfg.displayMode;
                j["commandlineFlags"] = rt.cfg.commandlineFlags;
                j["commandlineCustom"] = rt.cfg.commandlineCustom;
                j["logs"] = rt.logs;
                j["clientDllFound"] = fs::exists(exeDir / "FourMClient.dll") || fs::exists(exeDir / "../x86/FourMClient.dll");
                j["serverExeFound"] = fs::exists(exeDir / "FourMServer.exe");
                SendHttpResponse(c, "200 OK", "application/json", j.dump());
            } else if (path == "/api/servers") {
                std::vector<std::string> favs, recs;
                {
                    std::lock_guard<std::mutex> lk(rt.stateMutex);
                    favs = rt.cfg.favorites;
                    recs = rt.cfg.recents;
                }
                nlohmann::json arr = nlohmann::json::array();
                std::vector<std::string> all = favs;
                for (const auto& rec : recs) {
                    if (std::find(all.begin(), all.end(), rec) == all.end()) all.push_back(rec);
                }
                for (const auto& addr : all) {
                    auto p = ProbeHttpServer(addr);
                    p["favorite"] = (std::find(favs.begin(), favs.end(), addr) != favs.end());
                    arr.push_back(p);
                }
                SendHttpResponse(c, "200 OK", "application/json", arr.dump());
            } else if (path == "/api/probe" && method == "POST") {
                try {
                    auto j = nlohmann::json::parse(body);
                    std::string addr = j.value("address", "127.0.0.1:30120");
                    auto p = ProbeHttpServer(addr);
                    SendHttpResponse(c, "200 OK", "application/json", p.dump());
                } catch (...) {
                    SendHttpResponse(c, "400 Bad Request", "application/json", "{\"error\":\"invalid_json\"}");
                }
            } else if (path == "/api/settings" && method == "POST") {
                try {
                    auto j = nlohmann::json::parse(body);
                    std::string newNick;
                    bool restartRequired = false;
                    {
                        std::lock_guard<std::mutex> lk(rt.stateMutex);
                        if (j.contains("nickname")) rt.cfg.nickname = j["nickname"].get<std::string>();
                        if (j.contains("gtaPath")) {
                            std::string gp = j["gtaPath"].get<std::string>();
                            if (gp != rt.cfg.gtaPath) restartRequired = true;
                            rt.cfg.gtaPath = gp;
                        }
                        if (j.contains("width") && j.contains("height")) {
                            int nw = j["width"].get<int>();
                            int nh = j["height"].get<int>();
                            if (nw >= 640 && nh >= 480) {
                                if (nw != rt.cfg.lastGtaWidth || nh != rt.cfg.lastGtaHeight) restartRequired = true;
                                rt.cfg.lastGtaWidth = nw;
                                rt.cfg.lastGtaHeight = nh;
                            }
                        }
                        if (j.contains("displayMode")) {
                            std::string dm = j["displayMode"].get<std::string>();
                            if (dm != "fullscreen" && dm != "windowed") dm = "fullscreen";
                            if (dm != rt.cfg.displayMode) restartRequired = true;
                            rt.cfg.displayMode = dm;
                        }
                        if (j.contains("commandlineFlags") && j["commandlineFlags"].is_array()) {
                            auto nf = j["commandlineFlags"].get<std::vector<std::string>>();
                            if (nf != rt.cfg.commandlineFlags) restartRequired = true;
                            rt.cfg.commandlineFlags = nf;
                        }
                        if (j.contains("commandlineCustom")) {
                            std::string nc = j["commandlineCustom"].get<std::string>();
                            if (nc != rt.cfg.commandlineCustom) restartRequired = true;
                            rt.cfg.commandlineCustom = nc;
                        }
                        if (j.contains("discordRpc")) rt.cfg.discordRpc = j["discordRpc"].get<bool>();
                        if (j.contains("discordShowChar")) rt.cfg.discordShowChar = j["discordShowChar"].get<bool>();
                        if (j.contains("crashUploadConsent")) rt.cfg.crashUploadConsent = j["crashUploadConsent"].get<bool>();
                        auto gta = AutoDetectGtaIV(rt.cfg.gtaPath);
                        if (gta.found) {
                            WriteGtaCommandlineFile(gta.path, rt.cfg.lastGtaWidth, rt.cfg.lastGtaHeight,
                                                    rt.cfg.displayMode, rt.cfg.commandlineFlags, rt.cfg.commandlineCustom);
                        }
                        if (rt.gtaHwnd && IsWindow(rt.gtaHwnd) &&
                            (rt.cfg.displayMode == "fullscreen" || rt.cfg.displayMode == "borderless")) {
                            int sw = (std::max)(640, GetSystemMetrics(SM_CXSCREEN));
                            int sh = (std::max)(480, GetSystemMetrics(SM_CYSCREEN));
                            if (rt.cfg.displayMode == "fullscreen" && GetParent(rt.gtaHwnd) != nullptr) {
                                SetParent(rt.gtaHwnd, nullptr);
                                rt.gtaEmbedded.store(false);
                            }
                            SetWindowLongW(rt.gtaHwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
                            SetWindowPos(rt.gtaHwnd, HWND_TOP, 0, 0, sw, sh,
                                         SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_ASYNCWINDOWPOS);
                        }
                        SaveConfig(cfgPath, rt.cfg);
                        newNick = rt.cfg.nickname;
                    }
                    rt.AppendLog("Saved settings (nickname=" + newNick + (restartRequired ? ", restart recommended" : "") + ")");
                    nlohmann::json resp = {{"ok", true}, {"restartRequired", restartRequired && rt.IsTrackedGtaAlive()}};
                    SendHttpResponse(c, "200 OK", "application/json", resp.dump());
                } catch (...) {
                    SendHttpResponse(c, "400 Bad Request", "application/json", "{\"error\":\"invalid_json\"}");
                }
            } else if (path == "/api/browse-gta" && method == "POST") {
                std::string picked = BrowseForGtaFolder();
                nlohmann::json resp = {{"ok", !picked.empty()}, {"path", picked}};
                SendHttpResponse(c, "200 OK", "application/json", resp.dump());
            } else if (path == "/api/mods" && method == "GET") {
                std::lock_guard<std::mutex> lk(rt.stateMutex);
                auto gta = AutoDetectGtaIV(rt.cfg.gtaPath);
                nlohmann::json resp = {
                    {"autoInstallFusionFix", rt.cfg.autoInstallFusionFix},
                    {"fusionFix", GetFusionFixStatus(exeDir, gta.path, rt.cfg.fusionFixEnabled)}
                };
                SendHttpResponse(c, "200 OK", "application/json", resp.dump());
            } else if (path == "/api/mods/fusionfix/install" && method == "POST") {
                std::string gtaDir;
                {
                    std::lock_guard<std::mutex> lk(rt.stateMutex);
                    gtaDir = AutoDetectGtaIV(rt.cfg.gtaPath).path;
                }
                std::string err;
                if (InstallFusionFixFromGitHub(exeDir, gtaDir, err)) {
                    {
                        std::lock_guard<std::mutex> lk(rt.stateMutex);
                        rt.cfg.fusionFixEnabled = true;
                        SaveConfig(rt.cfgPath, rt.cfg);
                    }
                    rt.AppendLog("[Mods] Installed & staged GTAIV.EFLC.FusionFix into " + gtaDir);
                    SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true}");
                } else {
                    SendHttpResponse(c, "200 OK", "application/json", nlohmann::json({{"ok", false}, {"error", err}}).dump());
                }
            } else if (path == "/api/mods/fusionfix/toggle" && method == "POST") {
                try {
                    auto j = nlohmann::json::parse(body);
                    std::string gtaDir;
                    bool ok = true;
                    std::string err;
                    {
                        std::lock_guard<std::mutex> lk(rt.stateMutex);
                        gtaDir = AutoDetectGtaIV(rt.cfg.gtaPath).path;
                        if (j.contains("autoInstall")) rt.cfg.autoInstallFusionFix = j["autoInstall"].get<bool>();
                        if (j.contains("enabled")) {
                            bool en = j["enabled"].get<bool>();
                            rt.cfg.fusionFixEnabled = en;
                            if (en) ok = StageFusionFixToGta(exeDir, gtaDir, err);
                            else ok = UnstageFusionFixFromGta(exeDir, gtaDir);
                        }
                        SaveConfig(rt.cfgPath, rt.cfg);
                    }
                    SendHttpResponse(c, "200 OK", "application/json",
                        ok ? std::string("{\"ok\":true}") : nlohmann::json({{"ok", false}, {"error", err}}).dump());
                } catch (...) {
                    SendHttpResponse(c, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"invalid_json\"}");
                }
            } else if (path == "/api/mods/fusionfix/uninstall" && method == "POST") {
                std::string gtaDir;
                {
                    std::lock_guard<std::mutex> lk(rt.stateMutex);
                    gtaDir = AutoDetectGtaIV(rt.cfg.gtaPath).path;
                    rt.cfg.fusionFixEnabled = false;
                    SaveConfig(rt.cfgPath, rt.cfg);
                }
                UnstageFusionFixFromGta(exeDir, gtaDir);
                std::error_code ec;
                fs::remove_all(exeDir / "mods" / "FusionFix", ec);
                rt.AppendLog("[Mods] Uninstalled GTAIV.EFLC.FusionFix cleanly");
                SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true}");
            } else if (path == "/api/crash-reports" && method == "GET") {
                GtaInstallInfo gta;
                {
                    std::lock_guard<std::mutex> lk(rt.stateMutex);
                    gta = AutoDetectGtaIV(rt.cfg.gtaPath);
                }
                auto report = CollectCrashReports(gta.path, gta.version);
                SendHttpResponse(c, "200 OK", "application/json", report.dump());
            } else if (path == "/api/restart-launcher" && method == "POST") {
                SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true}");
                closesocket(c);
                wchar_t selfPathBuf[MAX_PATH] = {};
                DWORD nLen = GetModuleFileNameW(nullptr, selfPathBuf, MAX_PATH);
                std::wstring selfExe = (nLen > 0) ? std::wstring(selfPathBuf, nLen) : (exeDir / "FourMLauncher.exe").wstring();
                std::wstring selfDir = std::filesystem::path(selfExe).parent_path().wstring();
                HANDLE hOldGta = rt.hGtaProcess;
                if (hOldGta) {
                    TerminateProcess(hOldGta, 0);
                    CloseHandle(hOldGta);
                    rt.hGtaProcess = nullptr;
                }
                // Spawn detached cmd helper so this process exits completely (freeing mutex/port/WebView2) before relaunching.
                std::wstring cmd = L"cmd.exe /c \"ping 127.0.0.1 -n 3 >nul & start \"\" /D \"" + selfDir + L"\" \"" + selfExe + L"\"\"";
                STARTUPINFOW si{}; si.cb = sizeof(si);
                si.dwFlags = STARTF_USESHOWWINDOW;
                si.wShowWindow = SW_HIDE;
                PROCESS_INFORMATION pi{};
                if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                                   nullptr, selfDir.c_str(), &si, &pi)) {
                    CloseHandle(pi.hThread);
                    CloseHandle(pi.hProcess);
                }
                ExitProcess(0);
            } else if (path == "/api/favorites" && method == "POST") {
                try {
                    auto j = nlohmann::json::parse(body);
                    std::string addr = j.value("address", "");
                    bool add = j.value("add", true);
                    if (!addr.empty()) {
                        std::lock_guard<std::mutex> lk(rt.stateMutex);
                        auto it = std::find(rt.cfg.favorites.begin(), rt.cfg.favorites.end(), addr);
                        if (add && it == rt.cfg.favorites.end()) rt.cfg.favorites.push_back(addr);
                        if (!add && it != rt.cfg.favorites.end()) rt.cfg.favorites.erase(it);
                        SaveConfig(cfgPath, rt.cfg);
                    }
                    SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true}");
                } catch (...) {
                    SendHttpResponse(c, "400 Bad Request", "application/json", "{\"error\":\"invalid_json\"}");
                }
            } else if (path == "/api/connect" && method == "POST") {
                try {
                    auto j = nlohmann::json::parse(body);
                    std::string addr = j.value("address", "127.0.0.1:30120");
                    std::string pass = j.value("password", "");
                    std::string host = addr;
                    int port = 30120;
                    auto colon = addr.rfind(':');
                    if (colon != std::string::npos) {
                        host = addr.substr(0, colon);
                        port = std::stoi(addr.substr(colon + 1));
                    }

                    GtaInstallInfo gta;
                    std::string nick;
                    {
                        std::lock_guard<std::mutex> lk(rt.stateMutex);
                        if (std::find(rt.cfg.recents.begin(), rt.cfg.recents.end(), addr) == rt.cfg.recents.end()) {
                            rt.cfg.recents.insert(rt.cfg.recents.begin(), addr);
                            if (rt.cfg.recents.size() > 10) rt.cfg.recents.resize(10);
                            SaveConfig(cfgPath, rt.cfg);
                        }
                        gta = AutoDetectGtaIV(rt.cfg.gtaPath);
                        nick = rt.cfg.nickname;
                        rt.connectTitle = addr;
                    }

                    if (!gta.found || !gta.compatible) {
                        nlohmann::json err = {{"ok", false}, {"error", gta.statusMessage}};
                        rt.AppendLog("Launch blocked: " + gta.statusMessage);
                        SendHttpResponse(c, "200 OK", "application/json", err.dump());
                    } else {
                        std::lock_guard<std::mutex> launchLk(rt.launchMutex);
                        std::string safeFolder = addr;
                        for (char& ch : safeFolder) if (ch == ':' || ch == '/' || ch == '\\') ch = '_';
                        fs::path cacheRoot = exeDir / "cache" / safeFolder;

                        std::error_code ec;
                        BuildAddonStreamingFromCache(gta.path, cacheRoot, rt);
                        std::string currentAddonSig = ReadBootStreamKey(cacheRoot);
                        bool hasAddonStreaming = fs::exists(cacheRoot / "_fourm_merged" / "vehicles.ide", ec);
                        bool needsStreamRestart = rt.IsTrackedGtaAlive() && hasAddonStreaming &&
                            (rt.bootedCacheDir != cacheRoot.string() || rt.bootedAddonSig != currentAddonSig);

                        if (needsStreamRestart) {
                            rt.AppendLog("New/updated custom vehicles detected -> restarting GTA IV to mount addon cache cleanly...");
                            rt.restartingGta.store(true);
                            if (rt.hGtaProcess) {
                                TerminateProcess(rt.hGtaProcess, 0);
                                WaitForSingleObject(rt.hGtaProcess, 3000);
                                CloseHandle(rt.hGtaProcess);
                                rt.hGtaProcess = nullptr;
                            }
                            rt.gtaPid.store(0);
                            rt.gtaPreloaded.store(false);
                        }

                        // Write fourm_connect.json beside GTAIV.exe
                        nlohmann::json connCfg = {
                            {"host", host},
                            {"port", port},
                            {"nickname", nick},
                            {"password", pass},
                            {"cacheDir", cacheRoot.string()},
                            {"autoConnect", true},
                            {"preloadMode", false},
                            {"launcherUiUrl", url}
                        };
                        std::ofstream cf((fs::path(gta.path) / "fourm_connect.json").string());
                        cf << connCfg.dump(2);
                        cf.close();

                        if (rt.IsTrackedGtaAlive()) {
                            if (rt.hConnectEvent) SetEvent(rt.hConnectEvent);
                            rt.AppendLog("Connecting in-game GTA IV -> " + addr);
                            SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true,\"inGame\":true}");
                        } else {
                            {
                                std::lock_guard<std::mutex> cfgLk(rt.stateMutex);
                                WriteGtaCommandlineFile(gta.path, rt.cfg.lastGtaWidth, rt.cfg.lastGtaHeight,
                                                        rt.cfg.displayMode, rt.cfg.commandlineFlags, rt.cfg.commandlineCustom);
                            }
                            DWORD pid = 0;
                            bool needsElev = false;
                            std::string errMsg;
                            if (!LaunchInjectorCaptureGta(gta, exeDir, false, pid, needsElev, errMsg)) {
                                rt.restartingGta.store(false);
                                rt.AppendLog(errMsg);
                                SendHttpResponse(c, "200 OK", "application/json",
                                    nlohmann::json({{"ok", false}, {"error", errMsg}}).dump());
                            } else {
                                rt.bootedCacheDir = cacheRoot.string();
                                rt.bootedAddonSig = currentAddonSig;
                                if (pid != 0) {
                                    rt.gtaPid.store(pid);
                                    rt.hGtaProcess = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
                                }
                                rt.restartingGta.store(false);
                                if (rt.hConnectEvent) SetEvent(rt.hConnectEvent);
                                rt.AppendLog((needsElev ? "Requested elevation to launch GTA IV -> " : "Launched GTA IV -> ") + addr);
                                SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true}");
                            }
                        }
                    }
                } catch (...) {
                    SendHttpResponse(c, "400 Bad Request", "application/json", "{\"error\":\"connect_failed\"}");
                }
            } else if (path == "/api/sync-status" && method == "GET") {
                std::lock_guard<std::mutex> lk(syncMutex);
                nlohmann::json sj = {
                    {"active", syncState.active},
                    {"done", syncState.done},
                    {"ok", syncState.ok},
                    {"totalFiles", syncState.totalFiles},
                    {"doneFiles", syncState.doneFiles},
                    {"downloaded", syncState.downloaded},
                    {"cached", syncState.cached},
                    {"currentResource", syncState.currentResource},
                    {"currentFile", syncState.currentFile},
                    {"cacheDir", syncState.cacheDir},
                    {"error", syncState.error}
                };
                SendHttpResponse(c, "200 OK", "application/json", sj.dump());
            } else if (path == "/api/sync-resources" && method == "POST") {
                try {
                    auto j = nlohmann::json::parse(body);
                    std::string addr = j.value("address", "127.0.0.1:30120");
                    std::string host = addr;
                    uint16_t port = 30120;
                    auto colon = addr.rfind(':');
                    if (colon != std::string::npos) {
                        host = addr.substr(0, colon);
                        port = static_cast<uint16_t>(std::stoi(addr.substr(colon + 1)));
                    }

                    if (syncThread.joinable()) {
                        syncThread.join();
                    }
                    {
                        std::lock_guard<std::mutex> lk(syncMutex);
                        syncState = SyncProgressState{};
                        syncState.active = true;
                        syncState.currentResource = "manifest";
                        syncState.currentFile = "resources.json";
                    }

                    syncThread = std::thread([&, addr, host, port]() {
                        std::string resManifestRaw;
                        if (!HttpGetRaw(host, port, "/resources.json", resManifestRaw)) {
                            std::lock_guard<std::mutex> lk(syncMutex);
                            syncState.active = false;
                            syncState.done = true;
                            syncState.ok = false;
                            syncState.error = "Server /resources.json unreachable";
                            return;
                        }
                        try {
                            auto resArr = nlohmann::json::parse(resManifestRaw);
                            std::string safeFolder = addr;
                            for (char& ch : safeFolder) if (ch == ':' || ch == '/' || ch == '\\') ch = '_';
                            fs::path cacheRoot = exeDir / "cache" / safeFolder;
                            std::error_code ec;
                            fs::create_directories(cacheRoot, ec);
                            if (ec || !resArr.is_array()) throw std::runtime_error("Invalid resource manifest or cache");

                            int totalFiles = 0;
                            for (const auto& resObj : resArr) {
                                if (resObj.contains("files") && resObj["files"].is_array()) {
                                    totalFiles += static_cast<int>(resObj["files"].size());
                                }
                            }
                            {
                                std::lock_guard<std::mutex> lk(syncMutex);
                                syncState.totalFiles = totalFiles;
                                syncState.cacheDir = cacheRoot.string();
                            }

                            // Load fast client-side file index so unchanged 400 MB+ car packs skip re-hashing!
                            fs::path clientIdxPath = cacheRoot / "client_index.json";
                            nlohmann::json clientIdx = nlohmann::json::object();
                            if (fs::exists(clientIdxPath, ec)) {
                                try {
                                    std::ifstream cif(clientIdxPath);
                                    if (cif.is_open()) cif >> clientIdx;
                                    if (!clientIdx.is_object()) clientIdx = nlohmann::json::object();
                                } catch (...) { clientIdx = nlohmann::json::object(); }
                            }
                            bool clientIdxDirty = false;

                            int downloaded = 0, cached = 0, doneFiles = 0;
                            for (const auto& resObj : resArr) {
                                std::string resName = resObj.value("name", "");
                                if (resName.empty() || resName == "." || resName == ".." ||
                                    resName.find_first_of("/\\:") != std::string::npos || !resObj.contains("files"))
                                    throw std::runtime_error("Invalid resource name");

                                // Sync encrypted FPK1 bundle via FiveM-style shared CAS (cache/priv/<xx>/<hash>) + 0-byte hardlink into packs/<res>.fpack
                                fs::path cacheBase = cacheRoot.parent_path();
                                uint64_t packHash = resObj.value("packHash", uint64_t(0));
                                uint64_t packSize = resObj.value("packSize", uint64_t(0));
                                bool packReady = false;
                                if (packHash != 0 && packSize > 0) {
                                    fs::path privPack = PrivBlobPath(cacheBase, packHash);
                                    fs::path packFile = cacheRoot / "packs" / (resName + ".fpack");
                                    std::string pKey = "pack:" + resName;
                                    if (fs::is_regular_file(privPack, ec) && fs::file_size(privPack, ec) == packSize) {
                                        if (!fs::exists(packFile, ec)) EnsureHardLinkOrCopy(packFile, privPack);
                                        clientIdx[pKey] = {{"s", packSize}, {"h", packHash}};
                                        clientIdxDirty = true;
                                        packReady = true;
                                    } else {
                                        std::string packBytes;
                                        if (HttpGetRaw(host, port, "/files/" + resName + "/__pack__.fpack", packBytes)) {
                                            uint64_t ph = 14695981039346656037ULL;
                                            for (unsigned char ch : packBytes) { ph ^= ch; ph *= 1099511628211ULL; }
                                            if (ph == packHash && WritePrivBlobAtomic(cacheBase, packHash, packBytes)) {
                                                EnsureHardLinkOrCopy(packFile, privPack);
                                                clientIdx[pKey] = {{"s", packSize}, {"h", packHash}};
                                                clientIdxDirty = true;
                                                packReady = true;
                                            }
                                        }
                                    }
                                }

                                for (const auto& fObj : resObj["files"]) {
                                    std::string rel = fObj.value("path", "");
                                    uint64_t expectedHash = fObj.value("hash", uint64_t(0));
                                    uint64_t expectedSize = fObj.value("size", uint64_t(0));
                                    {
                                        std::lock_guard<std::mutex> lk(syncMutex);
                                        syncState.currentResource = resName;
                                        syncState.currentFile = rel;
                                    }
                                    if (rel.empty() || rel.find("..") != std::string::npos ||
                                        rel.find(':') != std::string::npos || fs::path(rel).has_root_path())
                                        throw std::runtime_error("Invalid resource file path");
                                    std::string relExt = ToLowerStr(fs::path(rel).extension().string());
                                    if (packReady && relExt != ".wft" && relExt != ".wtd") {
                                        // Stored encrypted inside cache/packs/<res>.fpack; remove any stale plaintext file!
                                        fs::path staleFile = cacheRoot / resName / rel;
                                        if (fs::exists(staleFile, ec)) fs::remove(staleFile, ec);
                                        cached++;
                                        doneFiles++;
                                        {
                                            std::lock_guard<std::mutex> lk(syncMutex);
                                            syncState.doneFiles = doneFiles;
                                            syncState.cached = cached;
                                        }
                                        continue;
                                    }
                                    {
                                        fs::path localFile = cacheRoot / resName / rel;
                                        std::string idxKey = resName + "/" + rel;
                                        bool match = false;
                                        // FiveM-style shared CAS check: if blob already exists in cache/priv/<xx>/<hash>, instant cache hit across ALL servers!
                                        if ((relExt == ".wft" || relExt == ".wtd") && expectedHash != 0) {
                                            fs::path privBlob = PrivBlobPath(cacheBase, expectedHash);
                                            if (fs::is_regular_file(privBlob, ec) &&
                                                (expectedSize == 0 || fs::file_size(privBlob, ec) == expectedSize)) {
                                                match = true;
                                                clientIdx[idxKey] = {{"s", expectedSize}, {"h", expectedHash}};
                                                clientIdxDirty = true;
                                            }
                                        }
                                        // If model is already packed into _fourm_merged/fourm_addons.img with matching hash/size, skip re-download!
                                        if (!match && (relExt == ".wft" || relExt == ".wtd") &&
                                            fs::exists(cacheRoot / "_fourm_merged" / "fourm_addons.img", ec) &&
                                            clientIdx.contains(idxKey) && clientIdx[idxKey].is_object() &&
                                            clientIdx[idxKey].value("s", uint64_t(0)) == expectedSize &&
                                            clientIdx[idxKey].value("h", uint64_t(0)) == expectedHash) {
                                            match = true;
                                        }
                                        if (!match && fs::exists(localFile, ec)) {
                                            uint64_t localSize = fs::file_size(localFile, ec);
                                            auto localMt = fs::last_write_time(localFile, ec);
                                            int64_t localMtTicks = ec ? 0 : static_cast<int64_t>(localMt.time_since_epoch().count());
                                            if (clientIdx.contains(idxKey) && clientIdx[idxKey].is_object() &&
                                                clientIdx[idxKey].value("s", uint64_t(0)) == localSize &&
                                                clientIdx[idxKey].value("m", int64_t(0)) == localMtTicks &&
                                                clientIdx[idxKey].value("h", uint64_t(0)) == expectedHash) {
                                                match = true;
                                            } else if (expectedSize == 0 || localSize == expectedSize) {
                                                std::ifstream lf(localFile, std::ios::binary);
                                                uint64_t h = 14695981039346656037ULL;
                                                char buf[65536];
                                                while (lf.good()) {
                                                    lf.read(buf, sizeof(buf));
                                                    std::streamsize got = lf.gcount();
                                                    for (std::streamsize i = 0; i < got; ++i) { h ^= static_cast<unsigned char>(buf[i]); h *= 1099511628211ULL; }
                                                }
                                                if (h == expectedHash) {
                                                    match = true;
                                                    clientIdx[idxKey] = {{"s", localSize}, {"m", localMtTicks}, {"h", h}};
                                                    clientIdxDirty = true;
                                                }
                                            }
                                        }
                                        if (match) {
                                            cached++;
                                        } else {
                                            std::string fileBytes;
                                            if (HttpGetRaw(host, port, "/files/" + resName + "/" + rel, fileBytes)) {
                                                uint64_t h = 14695981039346656037ULL;
                                                for (unsigned char ch : fileBytes) { h ^= ch; h *= 1099511628211ULL; }
                                                if (h != expectedHash) throw std::runtime_error("Resource checksum mismatch");
                                                if (relExt == ".wft" || relExt == ".wtd") {
                                                    // Store opaque content-addressed blob in cache/priv/<xx>/<hash> (no readable .wft/.wtd filename!)
                                                    if (!WritePrivBlobAtomic(cacheBase, h, fileBytes)) throw std::runtime_error("CAS write failed");
                                                    clientIdx[idxKey] = {{"s", fileBytes.size()}, {"h", h}};
                                                } else {
                                                    fs::create_directories(localFile.parent_path(), ec);
                                                    std::ofstream outF(localFile, std::ios::binary);
                                                    outF.write(fileBytes.data(), static_cast<std::streamsize>(fileBytes.size()));
                                                    outF.close();
                                                    if (!outF) throw std::runtime_error("Resource write failed");
                                                    auto mt = fs::last_write_time(localFile, ec);
                                                    int64_t mtTicks = ec ? 0 : static_cast<int64_t>(mt.time_since_epoch().count());
                                                    clientIdx[idxKey] = {{"s", fileBytes.size()}, {"m", mtTicks}, {"h", h}};
                                                }
                                                clientIdxDirty = true;
                                                downloaded++;
                                            } else throw std::runtime_error("Resource download failed");
                                        }
                                    }
                                    doneFiles++;
                                    {
                                        std::lock_guard<std::mutex> lk(syncMutex);
                                        syncState.doneFiles = doneFiles;
                                        syncState.downloaded = downloaded;
                                        syncState.cached = cached;
                                    }
                                }
                            }

                            if (clientIdxDirty) {
                                fs::path tmpIdx = clientIdxPath; tmpIdx += ".tmp";
                                std::ofstream coutF(tmpIdx, std::ios::binary | std::ios::trunc);
                                std::string dumped = clientIdx.dump();
                                coutF.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
                                coutF.close();
                                fs::rename(tmpIdx, clientIdxPath, ec);
                            }

                            std::ofstream mf(cacheRoot / "resources_manifest.json", std::ios::binary);
                            mf << resManifestRaw;
                            mf.close();
                            if (!mf) throw std::runtime_error("Manifest write failed");
                            {
                                std::string gp;
                                {
                                    std::lock_guard<std::mutex> clk(rt.stateMutex);
                                    gp = AutoDetectGtaIV(rt.cfg.gtaPath).path;
                                }
                                BuildAddonStreamingFromCache(gp, cacheRoot, rt);
                            }
                            std::lock_guard<std::mutex> lk(syncMutex);
                            syncState.active = false;
                            syncState.done = true;
                            syncState.ok = true;
                            syncState.cacheDir = cacheRoot.string();
                        } catch (...) {
                            std::lock_guard<std::mutex> lk(syncMutex);
                            syncState.active = false;
                            syncState.done = true;
                            syncState.ok = false;
                            syncState.error = "Resource sync failed: " + syncState.currentResource + "/" + syncState.currentFile;
                        }
                    });
                    SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true,\"started\":true}");
                } catch (...) {
                    SendHttpResponse(c, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"sync_failed\"}");
                }
            } else if (path == "/api/create-server" && method == "POST") {
                try {
                    auto j = nlohmann::json::parse(body);
                    fs::path srvDir = fs::exists(exeDir / "../FourM-Server/FourMServer.exe")
                        ? fs::weakly_canonical(exeDir / "../FourM-Server")
                        : exeDir;
                    fs::path srvExe = srvDir / "FourMServer.exe";
                    fs::path cfgOut = srvDir / "server.cfg";

                    std::ofstream out(cfgOut);
                    out << "sv_hostname \"" << j.value("hostname", "My FourM Server") << "\"\n"
                        << "sv_gamemode \"" << j.value("gamemode", "Freeroam") << "\"\n"
                        << "sv_tags \"" << j.value("tags", "gta4,freeroam,fourm") << "\"\n"
                        << "sv_port " << j.value("port", 30120) << "\n"
                        << "sv_maxclients " << j.value("maxclients", 32) << "\n"
                        << "sv_logLevel \"info\"\n"
                        << "sv_time " << j.value("hour", 12) << " 0\n"
                        << "sv_weather " << j.value("weather", 0) << "\n";
                    std::string pass = j.value("password", "");
                    if (!pass.empty()) out << "sv_password \"" << pass << "\"\n";
                    out << "\n";
                    if (j.contains("resources") && j["resources"].is_array()) {
                        for (const auto& rName : j["resources"]) {
                            out << "ensure " << rName.get<std::string>() << "\n";
                        }
                    } else {
                        out << "ensure chat\nensure freeroam\nensure admin\nensure custom-vehicles\n";
                    }
                    out.close();

                    bool started = false;
                    if (j.value("startNow", true) && fs::exists(srvExe)) {
                        ShellExecuteA(nullptr, "open", srvExe.string().c_str(), "server.cfg", srvDir.string().c_str(), SW_SHOWNORMAL);
                        started = true;
                    }
                    rt.AppendLog("Generated server.cfg in " + srvDir.string());
                    nlohmann::json res = {{"ok", true}, {"configPath", cfgOut.string()}, {"started", started}};
                    SendHttpResponse(c, "200 OK", "application/json", res.dump());
                } catch (...) {
                    SendHttpResponse(c, "400 Bad Request", "application/json", "{\"ok\":false,\"error\":\"create_server_failed\"}");
                }
            } else if (path == "/api/splash-ready" && method == "POST") {
                rt.splashDone.store(true);
                SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true}");
            } else if (path == "/api/start-server" && method == "POST") {
                fs::path srvExe = exeDir / "FourMServer.exe";
                if (fs::exists(srvExe)) {
                    ShellExecuteA(nullptr, "open", srvExe.string().c_str(), nullptr, exeDir.string().c_str(), SW_SHOWNORMAL);
                    rt.AppendLog("Started local FourMServer.exe");
                    SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true}");
                } else {
                    SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":false,\"error\":\"FourMServer.exe not found beside launcher\"}");
                }
            } else if (path == "/api/exit" && method == "POST") {
                SendHttpResponse(c, "200 OK", "application/json", "{\"ok\":true}");
                closesocket(c);
                if (rt.hGtaProcess && WaitForSingleObject(rt.hGtaProcess, 0) == WAIT_TIMEOUT) {
                    HWND gWnd = FindGtaWindowByPid(rt.gtaPid.load());
                    if (gWnd) PostMessageW(gWnd, WM_CLOSE, 0, 0);
                    if (WaitForSingleObject(rt.hGtaProcess, 1000) == WAIT_TIMEOUT) {
                        TerminateProcess(rt.hGtaProcess, 0);
                    }
                }
                rt.running.store(false);
                break;
            } else {
                // Static UI files
                std::string rel = (path == "/" || path.empty()) ? "index.html" : path.substr(1);
                if (rel.find("..") != std::string::npos) {
                    SendHttpResponse(c, "403 Forbidden", "text/plain", "Forbidden");
                } else {
                    fs::path file = uiDir / rel;
                    std::ifstream sf(file, std::ios::binary);
                    if (!sf.is_open()) {
                        SendHttpResponse(c, "404 Not Found", "text/plain", "Not Found");
                    } else {
                        std::ostringstream ss;
                        ss << sf.rdbuf();
                        SendHttpResponse(c, "200 OK", MimeTypeForExt(file.extension().string()), ss.str());
                    }
                }
            }
        }
        closesocket(c);
    }

    rt.running.store(false);
    rt.splashDone.store(true);
    closesocket(listenSock);
    if (splashThread.joinable()) splashThread.join();
    if (watchThread.joinable()) watchThread.join();
    if (syncThread.joinable()) syncThread.join();
    if (rt.hConnectEvent) CloseHandle(rt.hConnectEvent);
    if (rt.hGtaProcess) CloseHandle(rt.hGtaProcess);
    CoUninitialize();
    fourm::UdpSocket::ShutdownPlatform();
    return 0;
}
