#include <ctime>
#include "fourm_client/gtaiv_adapter.hpp"
#include "fourm/udp_socket.hpp"
#include "MinHook.h"
#include "fourm/clips.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")
#include <mmsystem.h>
#include <d3d9.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fourm::client {

namespace {
std::mutex g_logMutex;
std::condition_variable g_logCv;
std::vector<std::string> g_logQueue;
std::atomic<bool> g_logAsyncRunning{false};
std::thread g_logThread;
uint64_t g_logStartMs = 0;
std::atomic<bool> g_showStats{false};
std::atomic<bool> g_showNetgraph{false};

void WriteLogLinesDirect(const std::vector<std::string>& batch, bool forceFlush) {
    if (batch.empty()) return;
    static std::ofstream s_logFile("fourm_client.log", std::ios::app);
    if (!s_logFile.is_open()) return;
    static std::ofstream performance("fourm_perf_" + std::to_string(std::time(nullptr)) + "_" +
        std::to_string(GetCurrentProcessId()) + ".log");
    for (const auto& line : batch) {
        if (line.find("[Perf]") != std::string::npos || line.find("[GameSync]") != std::string::npos ||
            line.find("[LuaPerf]") != std::string::npos || line.find("[Motion]") != std::string::npos ||
            line.find("[Sync]") != std::string::npos || line.find("[CRASH]") != std::string::npos)
            performance << line << '\n';
        s_logFile << line << '\n';
    }
    if (forceFlush) { s_logFile.flush(); performance.flush(); }
}

void StartAsyncLogger() {
    if (g_logAsyncRunning.exchange(true)) return;
    g_logThread = std::thread([]() {
        std::vector<std::string> batch;
        batch.reserve(32);
        while (g_logAsyncRunning.load()) {
            {
                std::unique_lock<std::mutex> lk(g_logMutex);
                g_logCv.wait_for(lk, std::chrono::milliseconds(200), [] {
                    return !g_logAsyncRunning.load() || !g_logQueue.empty();
                });
                batch.swap(g_logQueue);
            }
            if (!batch.empty()) {
                WriteLogLinesDirect(batch, true);
                batch.clear();
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_logMutex);
            batch.swap(g_logQueue);
        }
        WriteLogLinesDirect(batch, true);
    });
}

void StopAsyncLogger() {
    if (!g_logAsyncRunning.exchange(false)) return;
    g_logCv.notify_all();
    if (g_logThread.joinable()) g_logThread.join();
}

void AdapterLog(const std::string& msg) {
    uint64_t elapsed = 0;
    DWORD tid = GetCurrentThreadId();
    char prefix[48];
    bool urgent = msg.find("[CRASH]") != std::string::npos || msg.find("[FATAL]") != std::string::npos;
    if (!g_logAsyncRunning.load()) {
        std::lock_guard<std::mutex> lock(g_logMutex);
        if (g_logStartMs == 0) g_logStartMs = GetTickCount64();
        elapsed = GetTickCount64() - g_logStartMs;
        std::snprintf(prefix, sizeof(prefix), "[%7llu ms][T%04lu] ",
                      static_cast<unsigned long long>(elapsed), static_cast<unsigned long>(tid));
        static std::ofstream s_earlyLog("fourm_client.log", std::ios::app);
        if (s_earlyLog.is_open()) {
            s_earlyLog << prefix << msg << "\n";
            s_earlyLog.flush();
        }
        return;
    }
    {
        std::lock_guard<std::mutex> lock(g_logMutex);
        if (g_logStartMs == 0) g_logStartMs = GetTickCount64();
        elapsed = GetTickCount64() - g_logStartMs;
        std::snprintf(prefix, sizeof(prefix), "[%7llu ms][T%04lu] ",
                      static_cast<unsigned long long>(elapsed), static_cast<unsigned long>(tid));
        if (g_logQueue.size() < 2048) {
            g_logQueue.emplace_back(std::string(prefix) + msg);
        }
    }
    if (urgent) g_logCv.notify_one();
}
GTAIVAdapter* g_adapter = nullptr;

using EndSceneFn = HRESULT(WINAPI*)(IDirect3DDevice9*);
using ResetFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using ScriptProcessFn = int(__cdecl*)();

EndSceneFn g_origEndScene = nullptr;
ResetFn g_origReset = nullptr;
ScriptProcessFn g_origScriptProcess = nullptr;
WNDPROC g_origWndProc = nullptr;
HWND g_gameHwnd = nullptr;

// GDI-backed dynamic D3D9 overlay texture (zero D3DX dependency)
IDirect3DTexture9* g_hudTex = nullptr;
IDirect3DTexture9* g_logoTex = nullptr;
int g_logoTexW = 0;
int g_logoTexH = 0;
IDirect3DStateBlock9* g_overlayState = nullptr;
std::atomic<bool> g_firstEndSceneReached{false};
std::atomic<HWND> g_brandedHwnd{nullptr};
std::mutex g_wndAttachMutex;

std::mutex g_logoPxMutex;
bool g_logoPxLoaded = false;
int g_logoPxW = 0;
int g_logoPxH = 0;
std::vector<uint32_t> g_logoPxArgb;
std::vector<uint32_t> g_logoPxMatte; // premultiplied onto matte black #121316 for StretchDIBits

HMODULE GetSelfModuleHandle() {
    static HMODULE s_mod = nullptr;
    if (!s_mod) {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&GetSelfModuleHandle),
            &s_mod);
        if (!s_mod) s_mod = GetModuleHandleW(L"FourMClient.dll");
        if (!s_mod) s_mod = GetModuleHandleW(nullptr);
    }
    return s_mod;
}

bool LoadEmbeddedLogoRaw(std::vector<uint8_t>& out) {
    out.clear();
    HMODULE mod = GetSelfModuleHandle();
    if (!mod) return false;
    HRSRC res = FindResourceW(mod, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
    if (!res) return false;
    DWORD sz = SizeofResource(mod, res);
    HGLOBAL hg = LoadResource(mod, res);
    if (!hg || sz == 0) return false;
    const void* ptr = LockResource(hg);
    if (!ptr) return false;
    out.assign(static_cast<const uint8_t*>(ptr), static_cast<const uint8_t*>(ptr) + sz);
    return !out.empty();
}

bool EnsureDecodedLogoPixels() {
    std::lock_guard<std::mutex> lk(g_logoPxMutex);
    if (g_logoPxLoaded) return !g_logoPxArgb.empty();
    g_logoPxLoaded = true;

    std::vector<uint8_t> png;
    if (!LoadEmbeddedLogoRaw(png)) return false;

    Gdiplus::GdiplusStartupInput gsi;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &gsi, nullptr) != Gdiplus::Ok) return false;

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, png.size());
    if (hMem) {
        void* dst = GlobalLock(hMem);
        if (dst) {
            std::memcpy(dst, png.data(), png.size());
            GlobalUnlock(hMem);
        }
        IStream* stream = nullptr;
        if (SUCCEEDED(CreateStreamOnHGlobal(hMem, TRUE, &stream)) && stream) {
            Gdiplus::Bitmap* bmp = Gdiplus::Bitmap::FromStream(stream, FALSE);
            if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
                UINT w = bmp->GetWidth();
                UINT h = bmp->GetHeight();
                if (w > 0 && h > 0 && w <= 2048 && h <= 2048) {
                    Gdiplus::Rect rc(0, 0, static_cast<INT>(w), static_cast<INT>(h));
                    Gdiplus::BitmapData bd{};
                    if (bmp->LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
                        g_logoPxW = static_cast<int>(w);
                        g_logoPxH = static_cast<int>(h);
                        g_logoPxArgb.resize(static_cast<size_t>(w) * h);
                        g_logoPxMatte.resize(static_cast<size_t>(w) * h);
                        for (UINT y = 0; y < h; ++y) {
                            const auto* srcRow = reinterpret_cast<const uint32_t*>(
                                static_cast<const uint8_t*>(bd.Scan0) + y * bd.Stride);
                            for (UINT x = 0; x < w; ++x) {
                                uint32_t px = srcRow[x];
                                g_logoPxArgb[static_cast<size_t>(y) * w + x] = px;
                                uint32_t a = (px >> 24) & 0xFFu;
                                uint32_t r = (px >> 16) & 0xFFu;
                                uint32_t g = (px >> 8) & 0xFFu;
                                uint32_t b = px & 0xFFu;
                                uint32_t inv = 255u - a;
                                uint32_t mr = (r * a + 18u * inv) / 255u;
                                uint32_t mg = (g * a + 19u * inv) / 255u;
                                uint32_t mb = (b * a + 22u * inv) / 255u;
                                g_logoPxMatte[static_cast<size_t>(y) * w + x] =
                                    0xFF000000u | (mr << 16) | (mg << 8) | mb;
                            }
                        }
                        bmp->UnlockBits(&bd);
                    }
                }
            }
            delete bmp;
            stream->Release();
        } else {
            GlobalFree(hMem);
        }
    }
    Gdiplus::GdiplusShutdown(token);
    return !g_logoPxArgb.empty();
}

void PaintMatteSplashToHdc(HDC hdc, const RECT& rc) {
    if (!hdc) return;
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return;

    HBRUSH matteBrush = CreateSolidBrush(RGB(18, 19, 22));
    FillRect(hdc, &rc, matteBrush);
    DeleteObject(matteBrush);

    if (EnsureDecodedLogoPixels() && g_logoPxW > 0 && g_logoPxH > 0) {
        int targetW = std::clamp(static_cast<int>(cw * 0.28f), 180, 440);
        if (targetW > cw - 40) targetW = std::max(64, cw - 40);
        int targetH = static_cast<int>(static_cast<double>(targetW) * g_logoPxH / g_logoPxW);
        int dx = rc.left + (cw - targetW) / 2;
        int dy = rc.top + (ch - targetH) / 2;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = g_logoPxW;
        bmi.bmiHeader.biHeight = -g_logoPxH;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        int prevMode = SetStretchBltMode(hdc, HALFTONE);
        SetBrushOrgEx(hdc, 0, 0, nullptr);
        StretchDIBits(hdc, dx, dy, targetW, targetH,
                      0, 0, g_logoPxW, g_logoPxH,
                      g_logoPxMatte.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        SetStretchBltMode(hdc, prevMode);
    }
}

struct FourMDisplayConfig {
    int mode = 1; // 0=windowed, 1=borderless, 2=fullscreen (both 1 & 2 fill the entire monitor seamlessly)
    int width = 0;
    int height = 0;
    bool loaded = false;
};

FourMDisplayConfig ReadFourMDisplayConfig() {
    FourMDisplayConfig cfg{};
    // 1) Primary source of truth: fourm_display.json written by FourMLauncher
    {
        std::ifstream jf("fourm_display.json");
        if (jf.is_open()) {
            std::string body((std::istreambuf_iterator<char>(jf)), std::istreambuf_iterator<char>());
            if (body.find("\"windowed\"") != std::string::npos) cfg.mode = 0;
            else if (body.find("\"borderless\"") != std::string::npos) cfg.mode = 1;
            else if (body.find("\"fullscreen\"") != std::string::npos) cfg.mode = 2;
            auto parseInt = [&](const char* key) -> int {
                auto p = body.find(key);
                if (p == std::string::npos) return 0;
                p = body.find(':', p);
                if (p == std::string::npos) return 0;
                return std::atoi(body.c_str() + p + 1);
            };
            cfg.width = parseInt("\"width\"");
            cfg.height = parseInt("\"height\"");
            cfg.loaded = true;
            return cfg;
        }
    }
    // 2) Fallback: commandline.txt
    std::ifstream cf("commandline.txt");
    bool wantFull = false, wantBorderless = false, wantWindowed = false;
    std::string tok;
    while (cf >> tok) {
        for (char& c : tok) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (tok == "-fullscreen") wantFull = true;
        else if (tok == "-borderless") wantBorderless = true;
        else if (tok == "-windowed") wantWindowed = true;
        else if (tok == "-width") { int v = 0; if (cf >> v) cfg.width = v; }
        else if (tok == "-height") { int v = 0; if (cf >> v) cfg.height = v; }
    }
    if (wantFull) cfg.mode = 2;
    else if (wantBorderless) cfg.mode = 1;
    else if (wantWindowed) cfg.mode = 0;
    else cfg.mode = 1;
    cfg.loaded = true;
    return cfg;
}

void ApplyDisplayModeToWindow(HWND hwnd, const FourMDisplayConfig& cfg) {
    if (!hwnd || !IsWindow(hwnd)) return;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    HWND topWnd = (root && IsWindow(root)) ? root : hwnd;
    if (GetParent(topWnd) != nullptr) return;

    HMONITOR mon = MonitorFromWindow(topWnd, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return;

    if (cfg.mode == 1 || cfg.mode == 2) {
        // True full-monitor borderless/stretched fullscreen (zero title bar, instant Alt-Tab, works at ANY reduced resolution!)
        LONG st = GetWindowLongW(topWnd, GWL_STYLE);
        LONG targetSt = (st & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_BORDER))
                        | WS_POPUP | WS_VISIBLE;
        if (st != targetSt) SetWindowLongW(topWnd, GWL_STYLE, targetSt);
        LONG ex = GetWindowLongW(topWnd, GWL_EXSTYLE);
        LONG targetEx = ex & ~(WS_EX_WINDOWEDGE | WS_EX_DLGMODALFRAME | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);
        if (ex != targetEx) SetWindowLongW(topWnd, GWL_EXSTYLE, targetEx);
        int mw = mi.rcMonitor.right - mi.rcMonitor.left;
        int mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
        SetWindowPos(topWnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mw, mh,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    } else {
        // Clean windowed mode with exact requested client resolution centered in work area
        LONG st = GetWindowLongW(topWnd, GWL_STYLE);
        LONG targetSt = (st & ~WS_POPUP) | WS_OVERLAPPEDWINDOW | WS_VISIBLE;
        if (st != targetSt) SetWindowLongW(topWnd, GWL_STYLE, targetSt);
        int cw = (cfg.width >= 640) ? cfg.width : 1280;
        int ch = (cfg.height >= 480) ? cfg.height : 720;
        RECT rc{0, 0, cw, ch};
        AdjustWindowRectEx(&rc, static_cast<DWORD>(targetSt), FALSE, static_cast<DWORD>(GetWindowLongW(topWnd, GWL_EXSTYLE)));
        int ww = rc.right - rc.left;
        int wh = rc.bottom - rc.top;
        int wx = mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - ww) / 2;
        int wy = mi.rcWork.top + ((mi.rcWork.bottom - mi.rcWork.top) - wh) / 2;
        SetWindowPos(topWnd, HWND_TOP, wx, wy, ww, wh,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    }
}

void ApplyFourMWindowBranding(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (g_brandedHwnd.load() == hwnd) return;
    HMODULE mod = GetSelfModuleHandle();
    if (!mod) return;

    static HICON s_iconBig = static_cast<HICON>(LoadImageW(mod, MAKEINTRESOURCEW(1), IMAGE_ICON, 48, 48, LR_SHARED));
    static HICON s_iconSmall = static_cast<HICON>(LoadImageW(mod, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_SHARED));

    auto brandOne = [&](HWND target) {
        if (!target || !IsWindow(target)) return;
        if (s_iconSmall) {
            SendMessageTimeoutW(target, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(s_iconSmall), SMTO_ABORTIFHUNG, 50, nullptr);
            SetClassLongPtrW(target, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(s_iconSmall));
        }
        if (s_iconBig) {
            SendMessageTimeoutW(target, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(s_iconBig), SMTO_ABORTIFHUNG, 50, nullptr);
            SetClassLongPtrW(target, GCLP_HICON, reinterpret_cast<LONG_PTR>(s_iconBig));
        }
        SetWindowTextW(target, L"FOURM \u2014 GTA IV");
    };

    brandOne(hwnd);
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (root && root != hwnd) brandOne(root);

    ApplyDisplayModeToWindow(hwnd, ReadFourMDisplayConfig());
    g_brandedHwnd.store(hwnd);
}

LRESULT CALLBACK Hooked_WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

void AttachGameWindowOnce(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    std::lock_guard<std::mutex> lk(g_wndAttachMutex);
    if (!g_gameHwnd) {
        g_gameHwnd = hwnd;
        ApplyFourMWindowBranding(hwnd);
        if (!g_origWndProc) {
            WNDPROC prev = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(Hooked_WndProc)));
            if (prev && prev != &Hooked_WndProc) {
                g_origWndProc = prev;
            }
            InvalidateRect(hwnd, nullptr, TRUE);
        }
    } else if (g_brandedHwnd.load() != g_gameHwnd) {
        ApplyFourMWindowBranding(g_gameHwnd);
    }
}

bool EnsureLogoTexture(IDirect3DDevice9* dev) {
    if (g_logoTex && g_logoTexW > 0 && g_logoTexH > 0) return true;
    if (!dev || !EnsureDecodedLogoPixels() || g_logoPxW <= 0 || g_logoPxH <= 0) return false;
    if (FAILED(dev->CreateTexture(static_cast<UINT>(g_logoPxW), static_cast<UINT>(g_logoPxH),
                                  1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &g_logoTex, nullptr)) || !g_logoTex) {
        if (FAILED(dev->CreateTexture(static_cast<UINT>(g_logoPxW), static_cast<UINT>(g_logoPxH),
                                      1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_logoTex, nullptr)) || !g_logoTex) {
            return false;
        }
    }
    D3DLOCKED_RECT lr{};
    if (SUCCEEDED(g_logoTex->LockRect(0, &lr, nullptr, 0))) {
        for (int y = 0; y < g_logoPxH; ++y) {
            std::memcpy(static_cast<uint8_t*>(lr.pBits) + y * lr.Pitch,
                        g_logoPxArgb.data() + static_cast<size_t>(y) * g_logoPxW,
                        static_cast<size_t>(g_logoPxW) * 4);
        }
        g_logoTex->UnlockRect(0);
        g_logoTexW = g_logoPxW;
        g_logoTexH = g_logoPxH;
        return true;
    }
    g_logoTex->Release();
    g_logoTex = nullptr;
    return false;
}

struct EnumCurPidWndCtx {
    DWORD pid = 0;
    HWND best = nullptr;
};

BOOL CALLBACK EnumCurPidWindowProc(HWND hwnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<EnumCurPidWndCtx*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ctx->pid) return TRUE;
    if (GetParent(hwnd) != nullptr) return TRUE;

    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, 128);
    if (_wcsicmp(cls, L"FourMD3D9Dummy") == 0 || _wcsicmp(cls, L"FourMNuiOverlayClass") == 0 ||
        _wcsicmp(cls, L"IME") == 0 || _wcsicmp(cls, L"MSCTFIME UI") == 0) {
        return TRUE;
    }
    if (_wcsicmp(cls, L"grcWindow") == 0) {
        ctx->best = hwnd;
        return FALSE;
    }
    if (IsWindowVisible(hwnd)) {
        RECT rc{};
        GetWindowRect(hwnd, &rc);
        if ((rc.right - rc.left) >= 200 && (rc.bottom - rc.top) >= 200 && !ctx->best) {
            ctx->best = hwnd;
        }
    }
    return TRUE;
}
bool g_hudUploaded=false;
int g_nuiCursorAdjust=0, g_menuCursorAdjust=0;
HDC g_memDc = nullptr;
HBITMAP g_dib = nullptr;
void* g_dibBits = nullptr;
HFONT g_font = nullptr;
constexpr int HUD_W = 560;
constexpr int HUD_H = 440;

struct HudVertex {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};
constexpr DWORD HUD_FVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

struct DuiDx9Tex {
    IDirect3DTexture9* tex = nullptr;
    int w = 0;
    int h = 0;
    uint64_t rev = 0;
};
std::unordered_map<uint32_t, DuiDx9Tex> g_duiTextures;

void ReleaseOverlaySurface() {
    g_hudUploaded=false;
    if (g_hudTex) { g_hudTex->Release(); g_hudTex = nullptr; }
    if (g_logoTex) { g_logoTex->Release(); g_logoTex = nullptr; }
    g_logoTexW = 0;
    g_logoTexH = 0;
    for (auto& [id, dt] : g_duiTextures) {
        if (dt.tex) dt.tex->Release();
    }
    g_duiTextures.clear();
    // Deleting the memory DC first deselects its bitmap and font.
    if (g_memDc) { DeleteDC(g_memDc); g_memDc = nullptr; }
    if (g_dib) { DeleteObject(g_dib); g_dib = nullptr; g_dibBits = nullptr; }
    if (g_font) { DeleteObject(g_font); g_font = nullptr; }
}

bool EnsureOverlaySurface(IDirect3DDevice9* dev) {
    if (g_hudTex && g_memDc && g_dibBits) return true;
    ReleaseOverlaySurface();

    if (FAILED(dev->CreateTexture(HUD_W, HUD_H, 1, D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_hudTex, nullptr))) {
        return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = HUD_W;
    bmi.bmiHeader.biHeight = -HUD_H; // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC screenDc = GetDC(nullptr);
    g_memDc = CreateCompatibleDC(screenDc);
    g_dib = CreateDIBSection(g_memDc, &bmi, DIB_RGB_COLORS, &g_dibBits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);
    if (!g_dib || !g_dibBits) {
        ReleaseOverlaySurface();
        return false;
    }
    SelectObject(g_memDc, g_dib);
    g_font = CreateFontW(16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                         DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    SelectObject(g_memDc, g_font);
    SetBkMode(g_memDc, TRANSPARENT);
    return true;
}

void DrawHudTextLine(int x, int y, COLORREF color, const std::string& utf8) {
    if (!g_memDc || utf8.empty()) return;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
    if (wlen <= 1) return;
    std::wstring w(wlen, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, w.data(), wlen);

    RECT shadow{x + 1, y + 1, HUD_W - 8, y + 22};
    SetTextColor(g_memDc, RGB(0, 0, 0));
    DrawTextW(g_memDc, w.c_str(), -1, &shadow, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);

    RECT rc{x, y, HUD_W - 8, y + 22};
    SetTextColor(g_memDc, color);
    DrawTextW(g_memDc, w.c_str(), -1, &rc, DT_LEFT | DT_SINGLELINE | DT_NOPREFIX);
}

static std::mutex g_d3dMutex;
static std::atomic<uint32_t> g_lastNativeHash{0};
static thread_local int g_sehGuardDepth = 0;
static char g_activeLuaResource[64] = "none";

static void SafeRenderOverlayInner(GTAIVAdapter* adapter, IDirect3DDevice9* dev) {
    __try {
        adapter->RenderOverlay(dev);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void SafeRenderOverlay(GTAIVAdapter* adapter, IDirect3DDevice9* dev) {
    ++g_sehGuardDepth;
    SafeRenderOverlayInner(adapter, dev);
    --g_sehGuardDepth;
}

HRESULT WINAPI Hooked_EndScene(IDirect3DDevice9* dev) {
    if (g_adapter && dev) {
        std::lock_guard<std::mutex> lock(g_d3dMutex);
        HRESULT coop = dev->TestCooperativeLevel();
        if (coop == D3D_OK) {
            SafeRenderOverlay(g_adapter, dev);
        } else if (coop == D3DERR_DEVICELOST || coop == D3DERR_DEVICENOTRESET) {
            g_adapter->OnDeviceLost();
        }
    }
    return g_origEndScene(dev);
}

HRESULT WINAPI Hooked_Reset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp) {
    if (g_adapter) {
        std::lock_guard<std::mutex> lock(g_d3dMutex);
        g_adapter->OnDeviceLost();
    }
    // Never mutate pp->Windowed / BackBufferWidth / BackBufferHeight inside Reset:
    // GTA IV's D3D9 device & GPU driver crash (0xC0000005) if Reset alters swap-chain
    // mode during init or Alt-Tab. Borderless stretching is handled purely via Win32 WS_POPUP.
    HRESULT hr = g_origReset(dev, pp);
    if (SUCCEEDED(hr) && pp && pp->Windowed && g_gameHwnd && IsWindow(g_gameHwnd)) {
        ApplyDisplayModeToWindow(g_gameHwnd, ReadFourMDisplayConfig());
    }
    return hr;
}

int __cdecl Hooked_ScriptProcess() {
    int r = g_origScriptProcess ? g_origScriptProcess() : 0;
    if (g_adapter) {
        g_adapter->OnGameTick();
    }
    return r;
}

uint8_t g_rageScriptThread[256] = {};
bool g_rageScriptInitialized = false;
int g_rageScriptFrames = 0;
uintptr_t g_gtaBase = 0;

struct RageThreadCollection {
    void** data;
    uint16_t count;
    uint16_t size;
};

void* __cdecl Hooked_GetRunningScriptThread() {
    return g_rageScriptThread;
}

bool __stdcall Hooked_IsEpisodeAvailable(int episode) {
    return (episode == 0);
}

static uintptr_t g_renderPhaseCont = 0;
static uintptr_t g_renderPhaseSkip = 0;
static uintptr_t g_addrMenuActive2 = 0;
static uintptr_t g_addrMenuPageId  = 0;
static uintptr_t g_menuBgCont      = 0;
static uintptr_t g_addrGetEncInt   = 0;

static int __fastcall Hooked_GetTotalAmmoKeepFirearm(uintptr_t totalAmmoPtr, uintptr_t /*unusedEdx*/) {
    using GetEncIntFn = int(__thiscall*)(uintptr_t);
    if (!g_addrGetEncInt || !totalAmmoPtr) return 0;
    int ammo = reinterpret_cast<GetEncIntFn>(g_addrGetEncInt)(totalAmmoPtr);
    if (ammo > 0) return ammo;

    // totalAmmoPtr points to CWeapon + 0x60 (m_nType at CWeapon + 0x18).
    const uintptr_t weaponPtr = totalAmmoPtr - 0x60;
    const uint32_t weaponId = *reinterpret_cast<const uint32_t*>(weaponPtr + 0x18);
    if (g_gtaBase && weaponId < 0x3C) {
        using GetWeaponInfoFn = const uint8_t*(__cdecl*)(int);
        const uint8_t* info = reinterpret_cast<GetWeaponInfoFn>(g_gtaBase + 0x524E80)(static_cast<int>(weaponId));
        if (info) {
            const int32_t slot = *reinterpret_cast<const int32_t*>(info + 4);
            // Keep firearms (slots 2..7: handgun, shotgun, SMG, rifle, sniper, heavy);
            // leave throwables (slot 8: grenade/molotov) and melee (slot 1) on normal engine rules.
            if (slot >= 2 && slot <= 7) {
                return 1;
            }
        }
    }
    return ammo;
}

static void __declspec(naked) Hooked_RenderPhaseMenuCheck() {
    __asm {
        // Always keep the live 3D world rendering behind Map & Settings so opening ESC is instant
        // and the translucent backdrop shows the live world instead of a black void or oval artifact.
        jmp dword ptr [g_renderPhaseCont]
    }
}

static void __declspec(naked) Hooked_MenuBgAlphaPush() {
    __asm {
        // Always push translucent dark (0x48) instead of solid black (0xFF) on both Map & Settings.
        push 0x48
        jmp dword ptr [g_menuBgCont]
    }
}

static void ClearInitialLoadingScreens() {
    if (!g_gtaBase) return;
    int num = *reinterpret_cast<int*>(g_gtaBase + 0x14A8258);
    if (num < 0 || num > 64) return;
    for (int i = 0; i < num; ++i) {
        *reinterpret_cast<uint32_t*>(g_gtaBase + 0x14A8F48 + i * 400) = (i <= 4) ? 4u : static_cast<uint32_t>(i);
        if (i <= 4) {
            *reinterpret_cast<uint32_t*>(g_gtaBase + 0x14A8F40 + i * 400) = 0u;
        }
    }
}

static bool TryStartGameLoading(int& outV7) {
    outV7 = 0;
    int* pv7 = &outV7;
    uintptr_t obj = g_gtaBase + 0xCF8088;
    uintptr_t fnLoad = g_gtaBase + 0x1AF930;
    uintptr_t fnStart = g_gtaBase + 0x3B2DF0;
    __try {
        __asm {
            push pv7
            mov ecx, obj
            call fnLoad
        }
        *reinterpret_cast<uint32_t*>(g_gtaBase + 0xCF8078) = static_cast<uint32_t>(outV7);
        *reinterpret_cast<uint32_t*>(g_gtaBase + 0xCF805C) = static_cast<uint32_t>(outV7);
        if (outV7 > 0) {
            __asm {
                call fnStart
            }
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void SafeStartGameLoading() {
    if (!g_gtaBase) return;
    static bool s_started = false;
    if (s_started) return;
    s_started = true;
    int v7 = 0;
    if (TryStartGameLoading(v7)) {
        AdapterLog("[Adapter] StartGame_Loading skipped main menu (v7=" + std::to_string(v7) + ")");
    } else {
        AdapterLog("[Adapter] StartGame_Loading SEH caught");
    }
}

void __cdecl Hooked_RemoveInitialLoadingScreens() {
    SafeStartGameLoading();
    ClearInitialLoadingScreens();
}

void InstallRelJmp(uintptr_t from, uintptr_t to) {
    auto* p = reinterpret_cast<uint8_t*>(from);
    DWORD oldProt = 0;
    if (VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
        intptr_t rel = static_cast<intptr_t>(to) - (static_cast<intptr_t>(from) + 5);
        p[0] = 0xE9;
        std::memcpy(p + 1, &rel, 4);
        VirtualProtect(p, 5, oldProt, &oldProt);
    }
}

int __cdecl Hooked_ScriptProcess_IV1070(int) {
    if (g_adapter && g_gtaBase) {
        *reinterpret_cast<void**>(g_gtaBase + 0x1449AE0) = g_rageScriptThread;
        if (g_rageScriptFrames < 2) {
            ++g_rageScriptFrames;
            g_adapter->EnableNativeFinder(g_gtaBase + 0x1A76D0);
            // NATIVE_DO_SCREEN_FADE_IN = 0x04D72200
            if (auto fn = g_adapter->ResolveNative(0x04D72200)) {
                uint32_t ret[4] = {};
                uint32_t args[1] = {0};
                NativeCallContext ctx{};
                ctx.returnVal = ret;
                ctx.args = args;
                ctx.argCount = 1;
                fn(&ctx);
            }
        }
        if (!g_rageScriptInitialized) {
            g_rageScriptInitialized = true;
            auto* pool = reinterpret_cast<RageThreadCollection*>(g_gtaBase + 0x1583310);
            pool->count = 0;
            pool->size = 0;
            // NATIVE_CREATE_PLAYER = 0x335E3951 (matches IVMultiplayer CIVScriptHook)
            if (auto fn = g_adapter->ResolveNative(0x335E3951)) {
                uint32_t ret[4] = {};
                uint32_t playerIdx = 0;
                auto toU32 = [](float f) { uint32_t u; std::memcpy(&u, &f, 4); return u; };
                uint32_t args[5] = {
                    0,
                    toU32(0.0f),
                    toU32(0.0f),
                    toU32(0.0f),
                    reinterpret_cast<uint32_t>(&playerIdx)
                };
                NativeCallContext ctx{};
                ctx.returnVal = ret;
                ctx.args = args;
                ctx.argCount = 5;
                fn(&ctx);
                AdapterLog("[Adapter] CREATE_PLAYER invoked, playerIdx=" + std::to_string(playerIdx));
            } else {
                AdapterLog("[Adapter] ERROR: ResolveNative(CREATE_PLAYER) returned null!");
            }
            g_adapter->ApplyLocalSpawn({-341.36f, 1144.80f, 14.79f}, 100.0f);
            AdapterLog("[Adapter] Multiplayer scrThread initialized (Broker spawn, main.sco bypassed)");
        } else {
            g_adapter->OnGameTick();
        }
    }
    return 0;
}

static LRESULT SafeHandleWndMsg(GTAIVAdapter* adapter, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, bool& handled) {
    __try {
        handled = adapter->HandleWindowMessage(msg, wParam, lParam);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        handled = false;
        return 0;
    }
}

LRESULT CALLBACK Hooked_WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!g_firstEndSceneReached.load()) {
        if (msg == WM_ERASEBKGND) {
            return 1;
        }
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (hdc) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                PaintMatteSplashToHdc(hdc, rc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
    }
    if (g_adapter) {
        bool handled = false;
        SafeHandleWndMsg(g_adapter, hwnd, msg, wParam, lParam, handled);
        if (handled) return 0;
    }
    return g_origWndProc ? CallWindowProcW(g_origWndProc, hwnd, msg, wParam, lParam)
                         : DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Verified GTA IV 1.0.7.0 RAGE native hashes
constexpr uint32_t HASH_GET_PLAYER_CHAR         = 0x511454A9;
constexpr uint32_t HASH_GET_CHAR_COORDINATES    = 0x2B5C06E6;
constexpr uint32_t HASH_SET_CHAR_COORDINATES    = 0x689D0F5F;
constexpr uint32_t HASH_GET_CHAR_HEADING        = 0x057A3AC7;
constexpr uint32_t HASH_SET_CHAR_HEADING        = 0x46B5523B;
constexpr uint32_t HASH_GET_CHAR_HEALTH         = 0x4B6C2256;
constexpr uint32_t HASH_SET_CHAR_HEALTH         = 0x575E2880;
constexpr uint32_t HASH_SET_CHAR_VELOCITY       = 0x07C76803;
constexpr uint32_t HASH_TASK_JUMP               = 0x5E97106E;
constexpr uint32_t HASH_REQUEST_MODEL           = 0x502B5185;
constexpr uint32_t HASH_HAS_MODEL_LOADED        = 0x4E61480A;
constexpr uint32_t HASH_CREATE_CHAR             = 0x4A673763;
constexpr uint32_t HASH_DELETE_CHAR             = 0x0E3B49BF;
constexpr uint32_t HASH_CREATE_CAR              = 0x2F1D6843;
constexpr uint32_t HASH_DELETE_CAR              = 0x7F71342D;
constexpr uint32_t HASH_SET_CAR_COORDINATES     = 0x567B6C56;
constexpr uint32_t HASH_SET_CAR_HEADING         = 0x75E40528;
constexpr uint32_t HASH_WARP_CHAR_INTO_CAR      = 0x73D3504A;
constexpr uint32_t HASH_GIVE_WEAPON_TO_CHAR     = 0x03E90416;
constexpr uint32_t HASH_FORCE_WEATHER_NOW       = 0x63737D31;
constexpr uint32_t HASH_SET_TIME_OF_DAY         = 0x52100540;
constexpr uint32_t HASH_SET_CHAR_DUCKING        = 0x64302F16;
constexpr uint32_t HASH_IS_CHAR_IN_AIR          = 0x23C15141;
constexpr uint32_t HASH_SET_BLOCKING_NON_TEMP   = 0x76247429;
constexpr uint32_t HASH_FIRE_SINGLE_BULLET      = 0x30975326;
constexpr uint32_t HASH_TASK_AIM_GUN_AT_COORD   = 0x0AA202B0;
constexpr uint32_t HASH_SET_CHAR_VARIATION_DEF  = 0x4FB30DB6;
constexpr uint32_t HASH_GIVE_PED_FAKE_NAME      = 0x55E0158B;
constexpr uint32_t HASH_ADD_BLIP_FOR_CHAR       = 0x19A64C5D;
constexpr uint32_t HASH_REMOVE_BLIP             = 0x7BBF3625;
constexpr uint32_t HASH_SET_CHAR_INVINCIBLE     = 0x2A58578B;
constexpr uint32_t HASH_TASK_GO_STRAIGHT        = 0x19591255;
constexpr uint32_t HASH_CHANGE_PLAYER_MODEL     = 0x232F1A85;
constexpr uint32_t HASH_IS_CHAR_DUCKING         = 0x495D6021;
constexpr uint32_t HASH_GET_CURRENT_WEAPON      = 0x5AB8289F;
constexpr uint32_t HASH_SET_CURRENT_WEAPON      = 0x6CF44DD6;
constexpr uint32_t HASH_TASK_SHOOT_AT_COORD     = 0x705231A9;
constexpr uint32_t HASH_IS_CHAR_IN_ANY_CAR      = 0x71184DA3;
constexpr uint32_t HASH_IS_CHAR_IN_CAR          = 0x7D037B40;
constexpr uint32_t HASH_GET_CAR_CHAR_IS_USING   = 0x1B067237;
constexpr uint32_t HASH_GET_DRIVER_OF_CAR       = 0x22457083;
constexpr uint32_t HASH_GET_CAR_MODEL           = 0x5FF84497;
constexpr uint32_t HASH_GET_CAR_COORDINATES     = 0x2D432EAB;
constexpr uint32_t HASH_GET_CAR_HEADING         = 0x46803CFA;
constexpr uint32_t HASH_SET_CAR_FORWARD_SPEED   = 0x65BB0060;
constexpr uint32_t HASH_WARP_INTO_PASSENGER     = 0x172376FE;
constexpr uint32_t HASH_WARP_FROM_CAR_COORD     = 0x6A77506A;
constexpr uint32_t HASH_CLEAR_CHAR_TASKS        = 0x4AB470F3;
constexpr uint32_t HASH_CLEAR_CHAR_TASKS_IMM    = 0x3C116620;
constexpr uint32_t HASH_CLEAR_CHAR_SEC_TASK     = 0x7FC96DD5;
constexpr uint32_t HASH_IS_CHAR_GETTING_UP      = 0x4A906237;
constexpr uint32_t HASH_GET_CHAR_SPEED          = 0x3E156AFC;
constexpr uint32_t HASH_SET_CHAR_DESIRED_HEAD   = 0x6EF64079;
constexpr uint32_t HASH_TASK_ACHIEVE_HEADING    = 0x6D6A1261;
constexpr uint32_t HASH_GET_OFFSET_WORLD_COORDS = 0x737F24F9;
constexpr uint32_t HASH_TASK_COMBAT             = 0x1F157FD3;
// Additional verified GTA IV 1.0.7.0 native hashes (Four-MP / IVMultiplayer)
constexpr uint32_t HASH_DOES_CHAR_EXIST         = 0x46531797;
constexpr uint32_t HASH_DOES_VEHICLE_EXIST      = 0x67A42263;
constexpr uint32_t HASH_SET_CHAR_AS_MISSION     = 0x60EC0540;
constexpr uint32_t HASH_SET_CAR_AS_MISSION      = 0x210A33B2;
constexpr uint32_t HASH_MARK_CAR_NO_LONGER_NEED = 0x20C76FD1;
constexpr uint32_t HASH_BLOCK_CHAR_HEAD_IK      = 0x3EFA66E8;
constexpr uint32_t HASH_GET_CHAR_VELOCITY       = 0x3B977FD4;
constexpr uint32_t HASH_GET_CHAR_ARMOUR         = 0x3C756E54;
constexpr uint32_t HASH_ADD_ARMOUR_TO_CHAR      = 0x1C623537;
constexpr uint32_t HASH_IS_CHAR_DEAD            = 0x6A6B4F18;
constexpr uint32_t HASH_IS_CHAR_SWIMMING        = 0x75D21B78;
constexpr uint32_t HASH_IS_CHAR_IN_WATER        = 0x7B1F0130;
constexpr uint32_t HASH_IS_CHAR_SHOOTING        = 0x324D1594;
constexpr uint32_t HASH_IS_CHAR_SITTING_IN_CAR  = 0x309C265B;
constexpr uint32_t HASH_IS_CHAR_GETTING_IN_CAR  = 0x5C8C2E39;
constexpr uint32_t HASH_GET_AMMO_IN_CHAR_WEAPON = 0x23E140A9;
constexpr uint32_t HASH_SET_CHAR_AMMO           = 0x437D247E;
constexpr uint32_t HASH_SET_AMMO_IN_CLIP        = 0x6E1A0A84;
constexpr uint32_t HASH_HAS_CHAR_GOT_WEAPON     = 0x11F759DE;
constexpr uint32_t HASH_SET_PLAYER_FORCED_AIM   = 0x7E603872;
constexpr uint32_t HASH_SET_CHAR_COORDS_NO_OFF  = 0x355F3FEB; // SET_CHAR_COORDINATES_DONT_WARP_GANG_NO_OFFSET
constexpr uint32_t HASH_TASK_TOGGLE_DUCK        = 0x319E3A87;
constexpr uint32_t HASH_GET_VEHICLE_QUATERNION  = 0x6C5871D6;
constexpr uint32_t HASH_SET_VEHICLE_QUATERNION  = 0x43573596;
constexpr uint32_t HASH_GET_CAR_SPEED_VECTOR    = 0x112E7FB1;
constexpr uint32_t HASH_GET_CAR_SPEED           = 0x16DD2D00;
constexpr uint32_t HASH_GET_CAR_PITCH           = 0x61EE5C9A;
constexpr uint32_t HASH_GET_CAR_ROLL            = 0x09C95A65;
constexpr uint32_t HASH_SET_CAR_COORDS_NO_OFF   = 0x12D64378;
constexpr uint32_t HASH_GET_CAR_COLOURS         = 0x6CAC3D62;
constexpr uint32_t HASH_CHANGE_CAR_COLOUR       = 0x06441EAF;
constexpr uint32_t HASH_GET_EXTRA_CAR_COLOURS   = 0x25B87BCA;
constexpr uint32_t HASH_SET_EXTRA_CAR_COLOURS   = 0x6CB14354;
constexpr uint32_t HASH_GET_CAR_HEALTH          = 0x4D417CD3;
constexpr uint32_t HASH_SET_CAR_HEALTH          = 0x49B6525C;
constexpr uint32_t HASH_GET_ENGINE_HEALTH       = 0x2B0A05E0;
constexpr uint32_t HASH_SET_ENGINE_HEALTH       = 0x3F413561;
constexpr uint32_t HASH_IS_CAR_SIREN_ON         = 0x129A1569;
constexpr uint32_t HASH_SWITCH_CAR_SIREN        = 0x7781290F;
constexpr uint32_t HASH_IS_CAR_DEAD             = 0x2AAB340A;
constexpr uint32_t HASH_IS_CAR_ON_FIRE          = 0x189A2BB1;
constexpr uint32_t HASH_EXPLODE_CAR             = 0x505518A2;
constexpr uint32_t HASH_SET_CAR_ENGINE_ON       = 0x0CAA42D0;
constexpr uint32_t HASH_FORCE_CAR_LIGHTS        = 0x71B81DE7;
constexpr uint32_t HASH_GET_CAR_LOCK_STATUS     = 0x774426C2;
constexpr uint32_t HASH_LOCK_CAR_DOORS          = 0x6702757C;
constexpr uint32_t HASH_IS_CAR_DOOR_FULLY_OPEN  = 0x55444602;
constexpr uint32_t HASH_IS_CAR_DOOR_DAMAGED     = 0x5AFE791F;
constexpr uint32_t HASH_CONTROL_CAR_DOOR        = 0x194F76D4;
constexpr uint32_t HASH_BREAK_CAR_DOOR          = 0x18BD071B;
constexpr uint32_t HASH_OPEN_CAR_DOOR           = 0x1E352CEF;
constexpr uint32_t HASH_SHUT_CAR_DOOR           = 0x5E7A620E;
constexpr uint32_t HASH_CLOSE_ALL_CAR_DOORS     = 0x56B8674F;
constexpr uint32_t HASH_IS_CAR_TYRE_BURST       = 0x1DF623F9;
constexpr uint32_t HASH_BURST_CAR_TYRE          = 0x690D344F;
constexpr uint32_t HASH_GET_MAX_PASSENGERS      = 0x554014F1;
constexpr uint32_t HASH_IS_CAR_IN_AIR_PROPER    = 0x37BF18AC;
constexpr uint32_t HASH_IS_CAR_UPSIDEDOWN       = 0x2E291239;
constexpr uint32_t HASH_SET_CHAR_CANT_DRAG_OUT  = 0x2E5C36C0;
constexpr uint32_t HASH_TASK_ENTER_CAR_PASS     = 0x0A2C70AF;
constexpr uint32_t HASH_IS_PASSENGER_SEAT_FREE  = 0x1BDA0DA5;
constexpr uint32_t HASH_GET_CHAR_PASSENGER_SEAT = 0x5E756B51;
constexpr uint32_t HASH_GET_VEH_WOULD_ENTER     = 0x20430265;
constexpr uint32_t HASH_GET_DOOR_ANGLE_RATIO    = 0x44EA2669;
constexpr uint32_t HASH_SET_CAR_DOOR_LATCHED    = 0x0EAD6CFB;
constexpr uint32_t HASH_HAS_CHAR_DAMAGED_CAR    = 0x30A65021;
constexpr uint32_t HASH_HAS_CHAR_DAMAGED_CHAR   = 0x1DD624A0;
constexpr uint32_t HASH_SET_TIME_SCALE           = 0x24D467CC;
constexpr uint32_t HASH_IS_PLAYER_PRESSING_HORN  = 0x583A7A8B;
constexpr uint32_t HASH_SOUND_CAR_HORN           = 0x024859B5;
constexpr uint32_t HASH_START_CAR_FIRE           = 0x3D703ED7;
constexpr uint32_t HASH_EXTINGUISH_CAR_FIRE      = 0x63A40F58;
constexpr uint32_t HASH_FIX_CAR                  = 0x3D562F78;
constexpr uint32_t HASH_SET_VEHICLE_STEER_BIAS   = 0x091D1480;
constexpr uint32_t HASH_SET_CAR_ALWAYS_SKIDS     = 0x0B9F0356;
constexpr uint32_t HASH_TASK_CAR_TEMP_ACTION     = 0x11612815;
constexpr uint32_t HASH_GET_CHAR_DRAWABLE_VAR    = 0x1A1A6D83;
constexpr uint32_t HASH_GET_CHAR_TEXTURE_VAR     = 0x3A7B78C5;
constexpr uint32_t HASH_SET_CHAR_COMP_VAR        = 0x71A52973;
constexpr uint32_t HASH_GET_CHAR_PROP_INDEX      = 0x3AC85DB1;
constexpr uint32_t HASH_SET_CHAR_PROP_INDEX      = 0x5FE95249;
constexpr uint32_t HASH_IS_PED_CLIMBING          = 0x66F5118F;
constexpr uint32_t HASH_IS_VEH_WINDOW_INTACT     = 0x1D0B131A;
constexpr uint32_t HASH_SMASH_CAR_WINDOW         = 0x2CDF628C;
constexpr uint32_t HASH_IS_VEH_EXTRA_ON          = 0x4B920E81;
constexpr uint32_t HASH_TURN_OFF_VEH_EXTRA       = 0x05966824;
constexpr uint32_t HASH_GET_CAR_LIVERY           = 0x10237666;
constexpr uint32_t HASH_SET_CAR_LIVERY           = 0x2E9E149D;
constexpr uint32_t HASH_GET_VEH_DIRT_LEVEL       = 0x571152F5;
constexpr uint32_t HASH_SET_VEH_DIRT_LEVEL       = 0x02A57428;
constexpr uint32_t HASH_FIX_CAR_TYRE             = 0x0FDA7965;
constexpr uint32_t HASH_SET_HELI_BLADES_FULL     = 0x557C3641;
constexpr uint32_t HASH_DAMAGE_CAR               = 0x2D2B208A;
constexpr uint32_t HASH_ADD_EXPLOSION            = 0x32DA5E3A;
constexpr uint32_t HASH_IS_EXPLOSION_IN_SPHERE   = 0x47A77D2E;
constexpr uint32_t HASH_SET_SIREN_NO_DRIVER      = 0x47FD2517;
constexpr uint32_t HASH_IS_PED_IN_COVER          = 0x5C825D83;
constexpr uint32_t HASH_IS_CHAR_VISIBLE          = 0x0A0F19D1;
constexpr uint32_t HASH_SET_CHAR_VISIBLE         = 0x04CF0105;
constexpr uint32_t HASH_IS_CAR_IN_WATER          = 0x0FF342B2;
constexpr uint32_t HASH_GET_RADIO_STATION_INDEX  = 0x4E493AAF;
constexpr uint32_t HASH_RETUNE_RADIO_STATION     = 0x48ED6432;
constexpr uint32_t HASH_SET_VEH_INTERIORLIGHT    = 0x49EA22C8;
constexpr uint32_t HASH_SET_VEH_ALARM            = 0x0CF76EE0;
constexpr uint32_t HASH_TRIGGER_VEH_ALARM        = 0x5E5047AC;
constexpr uint32_t HASH_HAS_CHAR_DAMAGED_WEP    = 0x6DB26E07;
constexpr uint32_t HASH_CLEAR_LAST_DAMAGE_ENT   = 0x0AB9317B;
constexpr uint32_t HASH_CLEAR_LAST_WEP_DMG      = 0x718508B4;
constexpr uint32_t HASH_IS_CHAR_TOUCHING_VEH    = 0x307A4B8E;
constexpr uint32_t HASH_SET_CAR_DENSITY_MULT     = 0x0AA73A12;
constexpr uint32_t HASH_SET_RAND_CAR_DENSITY    = 0x073505E0;
constexpr uint32_t HASH_SET_PARKED_CAR_DENSITY  = 0x010C7044;
constexpr uint32_t HASH_SET_PED_DENSITY_MULT    = 0x540F2DF7;
constexpr uint32_t HASH_SET_SCEN_PED_DENSITY    = 0x3F0022F7;
constexpr uint32_t HASH_SWITCH_AMBIENT_PLANES   = 0x4E637988;
constexpr uint32_t HASH_MODEL_PLAYER_SP         = 0x6F0783F5;
constexpr uint32_t HASH_GET_CHAR_MODEL          = 0x0A3D60CE;
constexpr uint32_t HASH_IS_CHAR_MODEL           = 0x6C403ACC;
constexpr uint32_t HASH_MARK_MODEL_NO_LONG      = 0x00FA0E33;

static const char* g_syncPhase = "idle";

constexpr uint32_t DEFAULT_MP_PED_MODEL = 0x879495E2;  // MODEL_M_Y_MULTIPLAYER (verified in CIVScriptEnums.h)
constexpr uint32_t DEFAULT_VEHICLE_MODEL = 0x18F25AC7; // MODEL_INFERNUS (verified in CIVScriptEnums.h)

static bool SafeCallNativeInner(NativeHandlerFn fn, NativeCallContext* ctx) {
    __try {
        fn(ctx);
        ctx->FinishVectors();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool SafeCallNative(NativeHandlerFn fn, NativeCallContext* ctx) {
    ++g_sehGuardDepth;
    const bool ok = SafeCallNativeInner(fn, ctx);
    --g_sehGuardDepth;
    return ok;
}

template <typename... Args>
bool InvokeNativeVoid(NativeHandlerFn fn, Args... a) {
    if (!fn) return false;
    uint32_t raw[sizeof...(Args) + 1] = {};
    size_t idx = 0;
    auto pushArg = [&](auto val) {
        static_assert(sizeof(val) <= 4, "32-bit native arg expected");
        std::memcpy(&raw[idx++], &val, sizeof(val));
    };
    (pushArg(a), ...);

    uint32_t ret[4] = {};
    NativeCallContext ctx{};
    ctx.returnVal = ret;
    ctx.argCount = static_cast<uint32_t>(sizeof...(Args));
    ctx.args = raw;
    return SafeCallNative(fn, &ctx);
}

template <typename RetT, typename... Args>
RetT InvokeNativeRet(NativeHandlerFn fn, RetT defVal, Args... a) {
    if (!fn) return defVal;
    uint32_t raw[sizeof...(Args) + 1] = {};
    size_t idx = 0;
    auto pushArg = [&](auto val) {
        static_assert(sizeof(val) <= 4, "32-bit native arg expected");
        std::memcpy(&raw[idx++], &val, sizeof(val));
    };
    (pushArg(a), ...);

    RetT ret = defVal;
    NativeCallContext ctx{};
    ctx.returnVal = &ret;
    ctx.argCount = static_cast<uint32_t>(sizeof...(Args));
    ctx.args = raw;
    if (!SafeCallNative(fn, &ctx)) return defVal;
    return ret;
}

static uintptr_t GetVehiclePtr1070(uintptr_t baseAddr, uint32_t carHandle) {
    if (!baseAddr || !carHandle) return 0;
    uintptr_t pool = *reinterpret_cast<const uintptr_t*>(baseAddr + 0x1219240);
    if (!pool) return 0;
    using GetPoolElemFn = uintptr_t(__thiscall*)(uintptr_t pool, uint32_t handle);
    auto fn = reinterpret_cast<GetPoolElemFn>(baseAddr + 0x0026700);
    return fn(pool, carHandle);
}

static void ReadPedAppearance(GTAIVAdapter& adapter, uint32_t ped, PlayerAppearance& out) {
    auto fnGetDraw = adapter.ResolveNative(HASH_GET_CHAR_DRAWABLE_VAR);
    auto fnGetTex  = adapter.ResolveNative(HASH_GET_CHAR_TEXTURE_VAR);
    auto fnGetProp = adapter.ResolveNative(HASH_GET_CHAR_PROP_INDEX);
    uint32_t h = 2166136261u;
    auto mix = [&](uint8_t b) { h ^= b; h *= 16777619u; };
    for (int c = 0; c < 11; ++c) {
        int d = fnGetDraw ? InvokeNativeRet<int>(fnGetDraw, 0, ped, static_cast<uint32_t>(c)) : 0;
        int t = fnGetTex  ? InvokeNativeRet<int>(fnGetTex,  0, ped, static_cast<uint32_t>(c)) : 0;
        out.drawable[c] = static_cast<uint8_t>(std::clamp(d, 0, 255));
        out.texture[c]  = static_cast<uint8_t>(std::clamp(t, 0, 255));
        mix(out.drawable[c]);
        mix(out.texture[c]);
    }
    for (int p = 0; p < 3; ++p) {
        int idx = -1;
        if (fnGetProp) {
            InvokeNativeVoid(fnGetProp, ped, static_cast<uint32_t>(p), reinterpret_cast<uint32_t>(&idx));
        }
        out.propIndex[p] = static_cast<int8_t>(std::clamp(idx, -1, 127));
        out.propTex[p] = 0;
        mix(static_cast<uint8_t>(out.propIndex[p]));
    }
    out.hash = h ? h : 1u;
}

static void ApplyPedAppearance(GTAIVAdapter& adapter, uint32_t ped, const PlayerAppearance& apr) {
    if (apr.hash == 0) return;
    auto fnSetComp = adapter.ResolveNative(HASH_SET_CHAR_COMP_VAR);
    auto fnSetProp = adapter.ResolveNative(HASH_SET_CHAR_PROP_INDEX);
    if (fnSetComp) {
        for (int c = 0; c < 11; ++c) {
            InvokeNativeVoid(fnSetComp, ped, static_cast<uint32_t>(c),
                             static_cast<uint32_t>(apr.drawable[c]), static_cast<uint32_t>(apr.texture[c]));
        }
    }
    if (fnSetProp) {
        for (int p = 0; p < 3; ++p) {
            if (apr.propIndex[p] >= 0) {
                InvokeNativeVoid(fnSetProp, ped, static_cast<uint32_t>(p), static_cast<uint32_t>(apr.propIndex[p]));
            }
        }
    }
}

static void ReadFullVehicleSnapshot(GTAIVAdapter& adapter, uint32_t carHandle, uint64_t nowMs, VehicleStateSnapshot& out,
                                    uintptr_t gtaBase = 0, bool localPressingHorn = false, bool localLightsFallback = false,
                                    bool localHandbrake = false, bool scanSlowExtras = false) {
    auto fnGetCarCoords = adapter.ResolveNative(HASH_GET_CAR_COORDINATES);
    auto fnGetCarHeading = adapter.ResolveNative(HASH_GET_CAR_HEADING);
    auto fnGetCarPitch = adapter.ResolveNative(HASH_GET_CAR_PITCH);
    auto fnGetCarRoll = adapter.ResolveNative(HASH_GET_CAR_ROLL);
    auto fnGetQuat = adapter.ResolveNative(HASH_GET_VEHICLE_QUATERNION);
    auto fnGetSpeedVec = adapter.ResolveNative(HASH_GET_CAR_SPEED_VECTOR);
    auto fnGetCarHealth = adapter.ResolveNative(HASH_GET_CAR_HEALTH);
    auto fnGetEngHealth = adapter.ResolveNative(HASH_GET_ENGINE_HEALTH);
    auto fnGetColours = adapter.ResolveNative(HASH_GET_CAR_COLOURS);
    auto fnGetExtraColours = adapter.ResolveNative(HASH_GET_EXTRA_CAR_COLOURS);
    auto fnIsSiren = adapter.ResolveNative(HASH_IS_CAR_SIREN_ON);
    auto fnIsCarDead = adapter.ResolveNative(HASH_IS_CAR_DEAD);
    auto fnIsOnFire = adapter.ResolveNative(HASH_IS_CAR_ON_FIRE);
    auto fnIsInAir = adapter.ResolveNative(HASH_IS_CAR_IN_AIR_PROPER);
    auto fnIsUpsideDown = adapter.ResolveNative(HASH_IS_CAR_UPSIDEDOWN);
    auto fnGetLock = adapter.ResolveNative(HASH_GET_CAR_LOCK_STATUS);
    auto fnIsDoorOpen = adapter.ResolveNative(HASH_IS_CAR_DOOR_FULLY_OPEN);
    auto fnGetDoorAngle = adapter.ResolveNative(HASH_GET_DOOR_ANGLE_RATIO);
    auto fnIsDoorDmg = adapter.ResolveNative(HASH_IS_CAR_DOOR_DAMAGED);
    auto fnIsTyreBurst = adapter.ResolveNative(HASH_IS_CAR_TYRE_BURST);

    float vx = out.position.x, vy = out.position.y, vz = out.position.z;
    float pitch = 0.0f, roll = 0.0f, heading = out.rotation.z;
    if (fnGetCarCoords) InvokeNativeVoid(fnGetCarCoords, carHandle, reinterpret_cast<uint32_t>(&vx), reinterpret_cast<uint32_t>(&vy), reinterpret_cast<uint32_t>(&vz));
    if (fnGetCarHeading) InvokeNativeVoid(fnGetCarHeading, carHandle, reinterpret_cast<uint32_t>(&heading));
    if (fnGetCarPitch) InvokeNativeVoid(fnGetCarPitch, carHandle, reinterpret_cast<uint32_t>(&pitch));
    if (fnGetCarRoll) InvokeNativeVoid(fnGetCarRoll, carHandle, reinterpret_cast<uint32_t>(&roll));
    out.position = {vx, vy, vz};
    out.rotation = {pitch, roll, heading};

    if (fnGetQuat) {
        float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;
        InvokeNativeVoid(fnGetQuat, carHandle, reinterpret_cast<uint32_t>(&qx), reinterpret_cast<uint32_t>(&qy),
                         reinterpret_cast<uint32_t>(&qz), reinterpret_cast<uint32_t>(&qw));
        Quat q{qx, qy, qz, qw};
        if (q.IsFinite() && q.NormSq() > 0.01f) {
            out.quaternion = q.Normalized();
        }
    } else {
        float halfYaw = heading * (3.14159265f / 360.0f);
        out.quaternion = {0.0f, 0.0f, std::sin(halfYaw), std::cos(halfYaw)};
    }

    if (fnGetSpeedVec) {
        Vec3 spd{};
        InvokeNativeVoid(fnGetSpeedVec, carHandle, reinterpret_cast<uint32_t>(&spd), uint32_t(0));
        if (std::isfinite(spd.x) && std::isfinite(spd.y) && std::isfinite(spd.z)) {
            out.velocity = spd;
        }
    }

    if (fnGetCarHealth) {
        uint32_t hp = 1000;
        InvokeNativeVoid(fnGetCarHealth, carHandle, reinterpret_cast<uint32_t>(&hp));
        out.health = static_cast<float>(hp);
    }
    if (fnGetEngHealth) {
        out.engineHealth = InvokeNativeRet<float>(fnGetEngHealth, 1000.0f, carHandle);
    }
    if (fnGetColours) {
        int c1 = 0, c2 = 0;
        InvokeNativeVoid(fnGetColours, carHandle, reinterpret_cast<uint32_t>(&c1), reinterpret_cast<uint32_t>(&c2));
        out.colorPrimary = static_cast<uint8_t>(c1 & 0xFF);
        out.colorSecondary = static_cast<uint8_t>(c2 & 0xFF);
    }
    if (fnGetExtraColours) {
        int c3 = 0, c4 = 0;
        InvokeNativeVoid(fnGetExtraColours, carHandle, reinterpret_cast<uint32_t>(&c3), reinterpret_cast<uint32_t>(&c4));
        out.colorExtra1 = static_cast<uint8_t>(c3 & 0xFF);
        out.colorExtra2 = static_cast<uint8_t>(c4 & 0xFF);
    }

    uint16_t flags = VF_ENGINE_ON;
    if (fnIsSiren && InvokeNativeRet<int>(fnIsSiren, 0, carHandle) != 0) flags |= VF_SIREN_ON;
    if (fnIsCarDead && InvokeNativeRet<int>(fnIsCarDead, 0, carHandle) != 0) flags |= VF_DEAD;
    if (fnIsOnFire && InvokeNativeRet<int>(fnIsOnFire, 0, carHandle) != 0) flags |= VF_BURNING;
    if (fnIsInAir && InvokeNativeRet<int>(fnIsInAir, 0, carHandle) != 0) flags |= VF_IN_AIR;
    if (fnIsUpsideDown && InvokeNativeRet<int>(fnIsUpsideDown, 0, carHandle) != 0) flags |= VF_UPSIDEDOWN;
    if (localPressingHorn) flags |= VF_HORN_ON;
    if (localHandbrake) flags |= VF_HANDBRAKE;
    if ((flags & VF_SIREN_ON) && out.driverPlayerId == INVALID_PLAYER_ID) flags |= VF_SIREN_NO_DRIVER;

    if (gtaBase) {
        uintptr_t vehPtr = GetVehiclePtr1070(gtaBase, carHandle);
        if (vehPtr) {
            float steer = *reinterpret_cast<const float*>(vehPtr + 0x10C8);
            if (!std::isfinite(steer) || std::abs(steer) < 0.001f) {
                steer = *reinterpret_cast<const float*>(vehPtr + 0x10C4);
            }
            if (std::isfinite(steer)) {
                out.steeringAngle = std::clamp(steer, -1.0f, 1.0f);
            }
            float gas = *reinterpret_cast<const float*>(vehPtr + 0x10D8);
            float brk = *reinterpret_cast<const float*>(vehPtr + 0x10CC);
            if (std::isfinite(gas)) out.throttle = std::clamp(gas, -1.0f, 1.0f);
            if (std::isfinite(brk)) out.brake = std::clamp(brk, 0.0f, 1.0f);
            uint8_t lightForce = *reinterpret_cast<const uint8_t*>(vehPtr + 0x1112) & 0x3u;
            if (lightForce == 2) {
                flags |= VF_LIGHTS_ON;
            } else if (lightForce == 0 && localLightsFallback) {
                flags |= VF_LIGHTS_ON;
            }
        }
    } else if (localLightsFallback) {
        flags |= VF_LIGHTS_ON;
    }
    if (fnGetLock) {
        uint32_t ls = 0;
        InvokeNativeVoid(fnGetLock, carHandle, reinterpret_cast<uint32_t>(&ls));
        out.lockStatus = static_cast<uint8_t>(ls & 0xFF);
        if (ls >= 2) flags |= VF_LOCKED;
    }
    out.flags = flags;

    uint8_t openMask = 0, dmgMask = 0, tyreMask = 0;
    for (int d = 0; d < 6; ++d) {
        bool fullyOpen = (fnIsDoorOpen && InvokeNativeRet<int>(fnIsDoorOpen, 0, carHandle, static_cast<uint32_t>(d)) != 0);
        float angleRatio = 0.0f;
        if (fnGetDoorAngle) {
            InvokeNativeVoid(fnGetDoorAngle, carHandle, static_cast<uint32_t>(d), reinterpret_cast<uint32_t>(&angleRatio));
        }
        if (!std::isfinite(angleRatio)) angleRatio = 0.0f;
        angleRatio = std::clamp(angleRatio, 0.0f, 1.0f);
        if (fullyOpen && angleRatio < 0.95f) angleRatio = 1.0f;
        out.doorAngle[d] = static_cast<uint8_t>(std::lround(angleRatio * 255.0f));
        if (fullyOpen || angleRatio > 0.06f) openMask |= (1u << d);
        if (fnIsDoorDmg && InvokeNativeRet<int>(fnIsDoorDmg, 0, carHandle, static_cast<uint32_t>(d)) != 0) dmgMask |= (1u << d);
    }
    for (int t = 0; t < 8; ++t) {
        if (fnIsTyreBurst && InvokeNativeRet<int>(fnIsTyreBurst, 0, carHandle, static_cast<uint32_t>(t)) != 0) tyreMask |= (1u << t);
    }
    out.doorOpenMask = openMask;
    out.doorDamagedMask = dmgMask;
    out.tyreBurstMask = tyreMask;
    if (scanSlowExtras) {
        auto fnWinIntact = adapter.ResolveNative(HASH_IS_VEH_WINDOW_INTACT);
        uint8_t winBroken = 0;
        if (fnWinIntact) {
            for (int w = 0; w < 6; ++w) {
                if (InvokeNativeRet<int>(fnWinIntact, 0, carHandle, static_cast<uint32_t>(w)) == 0) {
                    winBroken |= static_cast<uint8_t>(1u << w);
                }
            }
        }
        out.windowBrokenMask = winBroken;

        auto fnExtraOn = adapter.ResolveNative(HASH_IS_VEH_EXTRA_ON);
        uint16_t exMask = 0;
        if (fnExtraOn) {
            for (int e = 1; e <= 12; ++e) {
                if (InvokeNativeRet<int>(fnExtraOn, 0, carHandle, static_cast<uint32_t>(e)) != 0) {
                    exMask |= static_cast<uint16_t>(1u << (e - 1));
                }
            }
        }
        out.extrasMask = exMask;

        if (auto fnGetLiv = adapter.ResolveNative(HASH_GET_CAR_LIVERY)) {
            int liv = 0;
            InvokeNativeVoid(fnGetLiv, carHandle, reinterpret_cast<uint32_t>(&liv));
            out.livery = static_cast<uint8_t>(std::clamp(liv, 0, 255));
        }
        if (auto fnGetDirt = adapter.ResolveNative(HASH_GET_VEH_DIRT_LEVEL)) {
            float dirt = 0.0f;
            InvokeNativeVoid(fnGetDirt, carHandle, reinterpret_cast<uint32_t>(&dirt));
            if (std::isfinite(dirt)) {
                out.dirtLevel = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(dirt * 16.0f)), 0, 255));
            }
        }
        if (auto fnInWater = adapter.ResolveNative(HASH_IS_CAR_IN_WATER)) {
            if (InvokeNativeRet<int>(fnInWater, 0, carHandle) != 0) out.flags |= VF_IN_WATER;
            else out.flags &= ~VF_IN_WATER;
        }
        if (out.driverPlayerId != INVALID_PLAYER_ID) {
            if (auto fnGetRad = adapter.ResolveNative(HASH_GET_RADIO_STATION_INDEX)) {
                int rIdx = InvokeNativeRet<int>(fnGetRad, -1);
                out.radioStation = (rIdx >= 0 && rIdx < 255) ? static_cast<uint8_t>(rIdx) : 255;
            }
        }
    }
    out.timestampMs = static_cast<uint32_t>(nowMs);
}
} // namespace

void GTAIVAdapter::Log(const std::string& msg) {
    AdapterLog(msg);
}

GTAIVAdapter::GTAIVAdapter() {
    g_adapter = this;
}

GTAIVAdapter::~GTAIVAdapter() {
    Shutdown();
    if (g_adapter == this) g_adapter = nullptr;
}

void GTAIVAdapter::DetectVersion() {
    HMODULE hMod = GetModuleHandleW(nullptr);
    baseAddr_ = reinterpret_cast<uintptr_t>(hMod);
    if (!hMod) return;

    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(baseAddr_);
    if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
        auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(baseAddr_ + dos->e_lfanew);
        if (nt->Signature == IMAGE_NT_SIGNATURE) {
            imageSize_ = nt->OptionalHeader.SizeOfImage;
        }
    }

    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(hMod, exePath, MAX_PATH);
    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeW(exePath, &dummy);
    if (sz == 0) return;

    std::vector<uint8_t> verBuf(sz);
    if (!GetFileVersionInfoW(exePath, 0, sz, verBuf.data())) return;

    VS_FIXEDFILEINFO* ffi = nullptr;
    UINT ffiLen = 0;
    if (!VerQueryValueW(verBuf.data(), L"\\", reinterpret_cast<LPVOID*>(&ffi), &ffiLen) || !ffi) return;

    uint16_t major = HIWORD(ffi->dwFileVersionMS);
    uint16_t minor = LOWORD(ffi->dwFileVersionMS);
    uint16_t build = HIWORD(ffi->dwFileVersionLS);
    uint16_t rev = LOWORD(ffi->dwFileVersionLS);

    if (major == 1 && minor == 0 && build == 4 && rev == 0) version_ = GameVersion::IV_1040;
    else if (major == 1 && minor == 0 && build == 7 && rev == 0) version_ = GameVersion::IV_1070;
    else if (major == 1 && minor == 0 && build == 8 && rev == 0) version_ = GameVersion::IV_1080;
    else if (major == 1 && minor == 2 && build == 0) version_ = GameVersion::IV_CE_12043;
    else version_ = GameVersion::Unknown;
}

std::string GTAIVAdapter::GetGameVersionString() const {
    switch (version_) {
        case GameVersion::IV_1040: return "1.0.4.0";
        case GameVersion::IV_1070: return "1.0.7.0";
        case GameVersion::IV_1080: return "1.0.8.0";
        case GameVersion::IV_CE_12043: return "1.2.0.x (Complete Edition)";
        default: return "Unknown";
    }
}

uintptr_t GTAIVAdapter::FindPattern(const uint8_t* pattern, const char* mask) const {
    if (!baseAddr_ || imageSize_ == 0) return 0;
    size_t maskLen = std::strlen(mask);
    const auto* scan = reinterpret_cast<const uint8_t*>(baseAddr_);
    for (size_t i = 0; i + maskLen <= imageSize_; ++i) {
        bool match = true;
        for (size_t j = 0; j < maskLen; ++j) {
            if (mask[j] != '?' && scan[i + j] != pattern[j]) {
                match = false;
                break;
            }
        }
        if (match) return baseAddr_ + i;
    }
    return 0;
}

NativeHandlerFn GTAIVAdapter::ResolveNative(uint32_t hash) {
    g_lastNativeHash.store(hash, std::memory_order_relaxed);
    if (!findNativeAddr_) return nullptr;
    static thread_local std::unordered_map<uint32_t, NativeHandlerFn> tl_cache;
    if (auto tlIt = tl_cache.find(hash); tlIt != tl_cache.end()) {
        return tlIt->second;
    }
    static std::mutex s_cacheMutex;
    static std::unordered_map<uint32_t, NativeHandlerFn> s_cache;
    {
        std::lock_guard<std::mutex> lk(s_cacheMutex);
        auto it = s_cache.find(hash);
        if (it != s_cache.end()) {
            tl_cache.emplace(hash, it->second);
            return it->second;
        }
    }
    uintptr_t fnAddr = findNativeAddr_;
    uintptr_t res = 0;
    __asm {
        push esi
        mov esi, hash
        call fnAddr
        pop esi
        mov res, eax
    }
    auto fn = reinterpret_cast<NativeHandlerFn>(res);
    {
        std::lock_guard<std::mutex> lk(s_cacheMutex);
        s_cache.emplace(hash, fn);
    }
    tl_cache.emplace(hash, fn);
    if (res == 0) {
        static std::unordered_set<uint32_t> s_missingLogged;
        if (s_missingLogged.insert(hash).second) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "[Native] WARNING: ResolveNative(0x%08X) returned NULL", hash);
            AdapterLog(buf);
        }
    }
    return fn;
}

static bool MatchesInstalled1070(HMODULE module) {
    if (!module) return false;
    auto base = reinterpret_cast<const uint8_t*>(module);
    auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0xf00) return false;
    auto nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
           nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
           nt->FileHeader.TimeDateStamp == 0x4bd9efbe && nt->OptionalHeader.SizeOfImage == 0x1851000;
}

namespace {

struct StreamedAssetEntry {
    std::string filePath;
    uint64_t fileSize = 0;
    uint8_t rscVersion = 0;
    uint32_t rscFlags = 0;
    bool hasRscHeader = false;
};

struct StreamedOpenHandle {
    HANDLE hFile = INVALID_HANDLE_VALUE;
    uint64_t fileSize = 0;
    uint64_t pos = 0;
};

std::mutex g_streamOverrideMutex;
std::unordered_map<std::string, StreamedAssetEntry> g_streamOverrides;
std::unordered_set<std::string> g_streamLoggedAssets;
std::atomic<bool> g_hasStreamOverrides{false};

std::mutex g_streamHandleMutex;
std::unordered_map<uint32_t, HANDLE> g_streamBulkHandles;
std::unordered_map<uint32_t, StreamedOpenHandle> g_streamOpenHandles;
uint32_t g_nextStreamHandleId = 1;

bool g_packfileVtableHooked = false;

using PackOpenFn = uint32_t(__thiscall*)(void*, const char*, bool);
using PackOpenBulkFn = uint32_t(__thiscall*)(void*, const char*, uint64_t*);
using PackReadFn = int(__thiscall*)(void*, uint32_t, void*, int);
using PackReadBulkFn = int(__thiscall*)(void*, uint32_t, uint64_t, void*, int);
using PackSeekFn = int(__thiscall*)(void*, uint32_t, int, int);
using PackCloseFn = int(__thiscall*)(void*, uint32_t);
using PackCloseBulkFn = int(__thiscall*)(void*, uint32_t);
using PackSizeFn = int(__thiscall*)(void*, uint32_t);
using PackGetFileSizeFn = uint64_t(__thiscall*)(void*, const char*);
using PackGetAttributesFn = uint32_t(__thiscall*)(void*, const char*);
using PackGetResourceVersionFn = uint32_t(__thiscall*)(void*, const char*, uint32_t*);
using PackGetBulkOffsetFn = uint32_t(__thiscall*)(void*, const char*);

PackOpenFn g_origPackOpen = nullptr;
PackOpenBulkFn g_origPackOpenBulk = nullptr;
PackReadFn g_origPackRead = nullptr;
PackReadBulkFn g_origPackReadBulk = nullptr;
PackSeekFn g_origPackSeek = nullptr;
PackCloseFn g_origPackClose = nullptr;
PackCloseBulkFn g_origPackCloseBulk = nullptr;
PackSizeFn g_origPackSize = nullptr;
PackGetFileSizeFn g_origPackGetFileSize = nullptr;
PackGetAttributesFn g_origPackGetAttributes = nullptr;
PackGetResourceVersionFn g_origPackGetResourceVersion = nullptr;
PackGetBulkOffsetFn g_origPackGetBulkOffset = nullptr;

std::string ExtractLowerBasename(const char* path) {
    if (!path || !*path) return {};
    const char* lastSlash = path;
    for (const char* p = path; *p; ++p) {
        if (*p == '/' || *p == '\\') lastSlash = p + 1;
    }
    std::string out(lastSlash);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool LookupStreamedAsset(const char* filename, StreamedAssetEntry& out, bool logServe = false) {
    if (!g_hasStreamOverrides.load(std::memory_order_relaxed)) return false;
    std::string base = ExtractLowerBasename(filename);
    if (base.empty()) return false;
    std::lock_guard<std::mutex> lk(g_streamOverrideMutex);
    auto it = g_streamOverrides.find(base);
    if (it == g_streamOverrides.end()) return false;
    out = it->second;
    if (logServe && g_streamLoggedAssets.insert(base).second) {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
                      "[Stream] Serving custom asset '%s' (%llu bytes, rsc=%d ver=%u flags=0x%08X)",
                      base.c_str(), static_cast<unsigned long long>(out.fileSize),
                      out.hasRscHeader ? 1 : 0, static_cast<unsigned>(out.rscVersion), out.rscFlags);
        AdapterLog(buf);
    }
    return true;
}

uint32_t __fastcall Hook_Packfile_Open(void* self, void*, const char* filename, bool readOnly) {
    StreamedAssetEntry entry;
    if (readOnly && LookupStreamedAsset(filename, entry, true)) {
        HANDLE hFile = CreateFileA(entry.filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            std::lock_guard<std::mutex> lk(g_streamHandleMutex);
            uint32_t id = 0xF3000000u | (g_nextStreamHandleId++ & 0x00FFFFFFu);
            g_streamOpenHandles[id] = {hFile, entry.fileSize, 0};
            return id;
        }
    }
    return g_origPackOpen(self, filename, readOnly);
}

uint32_t __fastcall Hook_Packfile_OpenBulk(void* self, void*, const char* filename, uint64_t* outOffset) {
    StreamedAssetEntry entry;
    if (LookupStreamedAsset(filename, entry, true)) {
        HANDLE hFile = CreateFileA(entry.filePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            if (outOffset) *outOffset = 0;
            std::lock_guard<std::mutex> lk(g_streamHandleMutex);
            uint32_t id = 0xF4000000u | (g_nextStreamHandleId++ & 0x00FFFFFFu);
            g_streamBulkHandles[id] = hFile;
            return id;
        }
    }
    return g_origPackOpenBulk(self, filename, outOffset);
}

int __fastcall Hook_Packfile_Read(void* self, void*, uint32_t handle, void* outBuf, int size) {
    if ((handle & 0xFF000000u) == 0xF3000000u) {
        if (!outBuf || size <= 0) return 0;
        HANDLE hFile = INVALID_HANDLE_VALUE;
        uint64_t pos = 0;
        {
            std::lock_guard<std::mutex> lk(g_streamHandleMutex);
            auto it = g_streamOpenHandles.find(handle);
            if (it == g_streamOpenHandles.end()) return -1;
            hFile = it->second.hFile;
            pos = it->second.pos;
        }
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(pos & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>(pos >> 32);
        DWORD bytesRead = 0;
        if (!ReadFile(hFile, outBuf, static_cast<DWORD>(size), &bytesRead, &ov)) {
            if (GetLastError() != ERROR_HANDLE_EOF) return -1;
        }
        {
            std::lock_guard<std::mutex> lk(g_streamHandleMutex);
            auto it = g_streamOpenHandles.find(handle);
            if (it != g_streamOpenHandles.end()) it->second.pos += bytesRead;
        }
        return static_cast<int>(bytesRead);
    }
    return g_origPackRead(self, handle, outBuf, size);
}

int __fastcall Hook_Packfile_ReadBulk(void* self, void*, uint32_t handle, uint64_t offset, void* outBuf, int size) {
    if ((handle & 0xFF000000u) == 0xF4000000u) {
        if (!outBuf || size <= 0) return 0;
        HANDLE hFile = INVALID_HANDLE_VALUE;
        {
            std::lock_guard<std::mutex> lk(g_streamHandleMutex);
            auto it = g_streamBulkHandles.find(handle);
            if (it == g_streamBulkHandles.end()) return -1;
            hFile = it->second;
        }
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>(offset >> 32);
        DWORD bytesRead = 0;
        if (!ReadFile(hFile, outBuf, static_cast<DWORD>(size), &bytesRead, &ov)) {
            if (GetLastError() != ERROR_HANDLE_EOF) return -1;
        }
        return static_cast<int>(bytesRead);
    }
    return g_origPackReadBulk(self, handle, offset, outBuf, size);
}

int __fastcall Hook_Packfile_Seek(void* self, void*, uint32_t handle, int offset, int whence) {
    if ((handle & 0xFF000000u) == 0xF3000000u) {
        std::lock_guard<std::mutex> lk(g_streamHandleMutex);
        auto it = g_streamOpenHandles.find(handle);
        if (it == g_streamOpenHandles.end()) return -1;
        int64_t target = static_cast<int64_t>(it->second.pos);
        if (whence == 0) target = offset;
        else if (whence == 1) target += offset;
        else if (whence == 2) target = static_cast<int64_t>(it->second.fileSize) + offset;
        if (target < 0) target = 0;
        if (static_cast<uint64_t>(target) > it->second.fileSize) target = static_cast<int64_t>(it->second.fileSize);
        it->second.pos = static_cast<uint64_t>(target);
        return static_cast<int>(it->second.pos);
    }
    return g_origPackSeek(self, handle, offset, whence);
}

int __fastcall Hook_Packfile_Close(void* self, void*, uint32_t handle) {
    if ((handle & 0xFF000000u) == 0xF3000000u) {
        HANDLE hFile = INVALID_HANDLE_VALUE;
        {
            std::lock_guard<std::mutex> lk(g_streamHandleMutex);
            auto it = g_streamOpenHandles.find(handle);
            if (it == g_streamOpenHandles.end()) return -1;
            hFile = it->second.hFile;
            g_streamOpenHandles.erase(it);
        }
        if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
        return 0;
    }
    return g_origPackClose(self, handle);
}

int __fastcall Hook_Packfile_CloseBulk(void* self, void*, uint32_t handle) {
    if ((handle & 0xFF000000u) == 0xF4000000u) {
        HANDLE hFile = INVALID_HANDLE_VALUE;
        {
            std::lock_guard<std::mutex> lk(g_streamHandleMutex);
            auto it = g_streamBulkHandles.find(handle);
            if (it == g_streamBulkHandles.end()) return -1;
            hFile = it->second;
            g_streamBulkHandles.erase(it);
        }
        if (hFile != INVALID_HANDLE_VALUE) CloseHandle(hFile);
        return 0;
    }
    return g_origPackCloseBulk(self, handle);
}

int __fastcall Hook_Packfile_Size(void* self, void*, uint32_t handle) {
    if ((handle & 0xFF000000u) == 0xF3000000u) {
        std::lock_guard<std::mutex> lk(g_streamHandleMutex);
        auto it = g_streamOpenHandles.find(handle);
        if (it == g_streamOpenHandles.end()) return -1;
        return static_cast<int>(it->second.fileSize);
    }
    return g_origPackSize(self, handle);
}

uint64_t __fastcall Hook_Packfile_GetFileSize(void* self, void*, const char* filename) {
    StreamedAssetEntry entry;
    if (LookupStreamedAsset(filename, entry)) {
        return entry.fileSize;
    }
    return g_origPackGetFileSize(self, filename);
}

uint32_t __fastcall Hook_Packfile_GetAttributes(void* self, void*, const char* filename) {
    StreamedAssetEntry entry;
    if (LookupStreamedAsset(filename, entry)) {
        return 1;
    }
    return g_origPackGetAttributes(self, filename);
}

uint32_t __fastcall Hook_Packfile_GetResourceVersion(void* self, void*, const char* filename, uint32_t* outFlags) {
    StreamedAssetEntry entry;
    if (LookupStreamedAsset(filename, entry, true) && entry.hasRscHeader) {
        if (outFlags) *outFlags = entry.rscFlags;
        return entry.rscVersion;
    }
    return g_origPackGetResourceVersion(self, filename, outFlags);
}

uint32_t __fastcall Hook_Packfile_GetBulkOffset(void* self, void*, const char* filename) {
    StreamedAssetEntry entry;
    if (LookupStreamedAsset(filename, entry)) {
        return 0;
    }
    return g_origPackGetBulkOffset(self, filename);
}

void InstallPackfileStreamingHooks(uintptr_t base) {
    if (g_packfileVtableHooked) return;
    // rage::fiPackfile vtable in GTAIV.exe 1.0.7.0: VA 0x00EB9F84 -> RVA 0xAB9F84
    auto* vtable = reinterpret_cast<uintptr_t*>(base + 0xAB9F84);
    DWORD oldProt = 0;
    if (!VirtualProtect(vtable, 32 * sizeof(uintptr_t), PAGE_READWRITE, &oldProt)) {
        AdapterLog("[Stream] VirtualProtect failed on fiPackfile vtable");
        return;
    }
    g_origPackOpen = reinterpret_cast<PackOpenFn>(vtable[1]);
    g_origPackOpenBulk = reinterpret_cast<PackOpenBulkFn>(vtable[2]);
    g_origPackRead = reinterpret_cast<PackReadFn>(vtable[5]);
    g_origPackReadBulk = reinterpret_cast<PackReadBulkFn>(vtable[6]);
    g_origPackSeek = reinterpret_cast<PackSeekFn>(vtable[9]);
    g_origPackClose = reinterpret_cast<PackCloseFn>(vtable[10]);
    g_origPackCloseBulk = reinterpret_cast<PackCloseBulkFn>(vtable[11]);
    g_origPackSize = reinterpret_cast<PackSizeFn>(vtable[12]);
    g_origPackGetFileSize = reinterpret_cast<PackGetFileSizeFn>(vtable[18]);
    g_origPackGetAttributes = reinterpret_cast<PackGetAttributesFn>(vtable[25]);
    g_origPackGetResourceVersion = reinterpret_cast<PackGetResourceVersionFn>(vtable[27]);
    g_origPackGetBulkOffset = reinterpret_cast<PackGetBulkOffsetFn>(vtable[29]);

    vtable[1] = reinterpret_cast<uintptr_t>(&Hook_Packfile_Open);
    vtable[2] = reinterpret_cast<uintptr_t>(&Hook_Packfile_OpenBulk);
    vtable[5] = reinterpret_cast<uintptr_t>(&Hook_Packfile_Read);
    vtable[6] = reinterpret_cast<uintptr_t>(&Hook_Packfile_ReadBulk);
    vtable[9] = reinterpret_cast<uintptr_t>(&Hook_Packfile_Seek);
    vtable[10] = reinterpret_cast<uintptr_t>(&Hook_Packfile_Close);
    vtable[11] = reinterpret_cast<uintptr_t>(&Hook_Packfile_CloseBulk);
    vtable[12] = reinterpret_cast<uintptr_t>(&Hook_Packfile_Size);
    vtable[18] = reinterpret_cast<uintptr_t>(&Hook_Packfile_GetFileSize);
    vtable[25] = reinterpret_cast<uintptr_t>(&Hook_Packfile_GetAttributes);
    vtable[27] = reinterpret_cast<uintptr_t>(&Hook_Packfile_GetResourceVersion);
    vtable[29] = reinterpret_cast<uintptr_t>(&Hook_Packfile_GetBulkOffset);

    VirtualProtect(vtable, 32 * sizeof(uintptr_t), oldProt, &oldProt);
    g_packfileVtableHooked = true;
    AdapterLog("[Stream] Hooked rage::fiPackfile vtable (0xAB9F84) for custom asset streaming");
}

void RegisterStreamedAssetFile(const std::filesystem::path& filePath) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(filePath, ec)) return;
    std::string ext = filePath.extension().string();
    for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (ext != ".wft" && ext != ".wtd") return;

    std::string base = filePath.filename().string();
    for (char& ch : base) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));

    uint64_t fsize = std::filesystem::file_size(filePath, ec);
    if (ec || fsize == 0) return;

    StreamedAssetEntry entry;
    entry.filePath = filePath.string();
    entry.fileSize = fsize;

    std::ifstream f(filePath, std::ios::binary);
    if (f.is_open()) {
        uint8_t hdr[12]{};
        f.read(reinterpret_cast<char*>(hdr), 12);
        if (f.gcount() == 12 && hdr[0] == 'R' && hdr[1] == 'S' && hdr[2] == 'C' && hdr[3] == 0x05) {
            uint32_t ver = 0;
            uint32_t flags = 0;
            std::memcpy(&ver, hdr + 4, 4);
            std::memcpy(&flags, hdr + 8, 4);
            entry.rscVersion = static_cast<uint8_t>(ver & 0xFFu);
            entry.rscFlags = flags;
            entry.hasRscHeader = true;
        }
    }

    std::lock_guard<std::mutex> lk(g_streamOverrideMutex);
    g_streamOverrides[base] = std::move(entry);
    g_hasStreamOverrides.store(true, std::memory_order_release);
}

// Lock-free, heap-free virtual file redirection: keeps GTA IV's game folder 100% untouched on disk by redirecting
// common/data/{vehicles.ide,handling.dat,carcols.dat,images.txt} and pc/models/cdimages/fourm_addons.img
// straight to <cacheDir>/_fourm_merged/* inside FourM's client cache.
// Never uses std::mutex, std::string/wstring, or AdapterLog inside CreateFile*/GetFileAttributes* hooks so
// early loader / CRT worker threads cannot trigger 0xc0000409 / loader-lock aborts.
struct VirtRedirectRule {
    char suffix[64];
    size_t suffixLen;
    char targetA[MAX_PATH];
    wchar_t targetW[MAX_PATH];
    std::atomic<uint32_t> hits;
    std::atomic<bool> logged;
};
VirtRedirectRule g_virtRules[8]{};
std::atomic<int> g_virtRuleCount{0};
bool g_virtPathHooksInstalled = false;

// Lock-free ring capture of early .ide/.dat/.txt/.img file opens inside GTAIV.exe so we can diagnose
// exact Win32 path formats asynchronously on the game tick without heap/mutex inside CreateFile*.
constexpr int MAX_SEEN_DATA_PATHS = 24;
char g_seenDataPaths[MAX_SEEN_DATA_PATHS][MAX_PATH]{};
std::atomic<int> g_seenDataCount{0};
std::atomic<int> g_seenDataFlushed{0};

inline bool EndsWithDataExtA(const char* s, size_t len) {
    if (!s || len < 5) return false;
    auto lc = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
    char c0 = lc(s[len - 4]), c1 = lc(s[len - 3]), c2 = lc(s[len - 2]), c3 = lc(s[len - 1]);
    return (c0 == '.' && ((c1 == 'i' && c2 == 'd' && c3 == 'e') ||
                          (c1 == 'd' && c2 == 'a' && c3 == 't') ||
                          (c1 == 't' && c2 == 'x' && c3 == 't') ||
                          (c1 == 'i' && c2 == 'm' && c3 == 'g')));
}

inline void RecordSeenDataPathA(const char* p) {
    if (!p || !*p) return;
    size_t len = 0;
    while (p[len] && len < MAX_PATH - 1) ++len;
    if (!EndsWithDataExtA(p, len)) return;
    int slot = g_seenDataCount.load(std::memory_order_relaxed);
    if (slot >= MAX_SEEN_DATA_PATHS) return;
    int idx = g_seenDataCount.fetch_add(1, std::memory_order_relaxed);
    if (idx < MAX_SEEN_DATA_PATHS) {
        std::memcpy(g_seenDataPaths[idx], p, len);
        g_seenDataPaths[idx][len] = '\0';
    }
}

using CreateFileAFn = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateFileWFn = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using GetFileAttributesAFn = DWORD(WINAPI*)(LPCSTR);
using GetFileAttributesWFn = DWORD(WINAPI*)(LPCWSTR);
using GetFileAttributesExAFn = BOOL(WINAPI*)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
using GetFileAttributesExWFn = BOOL(WINAPI*)(LPCWSTR, GET_FILEEX_INFO_LEVELS, LPVOID);

CreateFileAFn g_origCreateFileA = nullptr;
CreateFileWFn g_origCreateFileW = nullptr;
GetFileAttributesAFn g_origGetFileAttributesA = nullptr;
GetFileAttributesWFn g_origGetFileAttributesW = nullptr;
GetFileAttributesExAFn g_origGetFileAttributesExA = nullptr;
GetFileAttributesExWFn g_origGetFileAttributesExW = nullptr;

inline char FoldVirtCharA(char c) {
    if (c == '/') return '\\';
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    return c;
}

inline char FoldVirtCharW(wchar_t wc) {
    if (wc <= 0 || wc > 0x7F) return '\0';
    return FoldVirtCharA(static_cast<char>(wc));
}

inline bool IsVirtBoundaryA(char c) {
    return c == '\\' || c == '/' || c == ':';
}

inline int MatchVirtRuleA(const char* lpFileName) {
    int count = g_virtRuleCount.load(std::memory_order_acquire);
    if (!lpFileName || !*lpFileName || count <= 0) return -1;
    size_t len = 0;
    while (lpFileName[len] && len < 1024) ++len;
    if (len == 0 || len >= 1024) return -1;
    for (int r = 0; r < count; ++r) {
        size_t slen = g_virtRules[r].suffixLen;
        if (slen == 0 || len < slen) continue;
        if (len > slen && !IsVirtBoundaryA(lpFileName[len - slen - 1])) continue;
        size_t start = len - slen;
        bool eq = true;
        for (size_t i = 0; i < slen; ++i) {
            if (FoldVirtCharA(lpFileName[start + i]) != g_virtRules[r].suffix[i]) {
                eq = false;
                break;
            }
        }
        if (eq) return r;
    }
    return -1;
}

inline int MatchVirtRuleW(LPCWSTR lpFileName) {
    int count = g_virtRuleCount.load(std::memory_order_acquire);
    if (!lpFileName || !*lpFileName || count <= 0) return -1;
    size_t len = 0;
    while (lpFileName[len] && len < 1024) ++len;
    if (len == 0 || len >= 1024) return -1;
    for (int r = 0; r < count; ++r) {
        size_t slen = g_virtRules[r].suffixLen;
        if (slen == 0 || len < slen) continue;
        if (len > slen) {
            wchar_t prev = lpFileName[len - slen - 1];
            if (prev != L'\\' && prev != L'/' && prev != L':') continue;
        }
        size_t start = len - slen;
        bool eq = true;
        for (size_t i = 0; i < slen; ++i) {
            if (FoldVirtCharW(lpFileName[start + i]) != g_virtRules[r].suffix[i]) {
                eq = false;
                break;
            }
        }
        if (eq) return r;
    }
    return -1;
}

HANDLE WINAPI Hook_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                               LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
                               DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    RecordSeenDataPathA(lpFileName);
    int idx = MatchVirtRuleA(lpFileName);
    const char* usePath = lpFileName;
    if (idx >= 0) {
        g_virtRules[idx].hits.fetch_add(1, std::memory_order_relaxed);
        usePath = g_virtRules[idx].targetA;
    }
    return g_origCreateFileA(usePath, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                             dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

HANDLE WINAPI Hook_CreateFileW(LPCWSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                               LPSECURITY_ATTRIBUTES lpSecurityAttributes, DWORD dwCreationDisposition,
                               DWORD dwFlagsAndAttributes, HANDLE hTemplateFile) {
    int idx = MatchVirtRuleW(lpFileName);
    LPCWSTR usePath = lpFileName;
    if (idx >= 0) {
        g_virtRules[idx].hits.fetch_add(1, std::memory_order_relaxed);
        usePath = g_virtRules[idx].targetW;
    }
    return g_origCreateFileW(usePath, dwDesiredAccess, dwShareMode, lpSecurityAttributes,
                             dwCreationDisposition, dwFlagsAndAttributes, hTemplateFile);
}

DWORD WINAPI Hook_GetFileAttributesA(LPCSTR lpFileName) {
    int idx = MatchVirtRuleA(lpFileName);
    const char* usePath = (idx >= 0) ? g_virtRules[idx].targetA : lpFileName;
    return g_origGetFileAttributesA(usePath);
}

DWORD WINAPI Hook_GetFileAttributesW(LPCWSTR lpFileName) {
    int idx = MatchVirtRuleW(lpFileName);
    LPCWSTR usePath = (idx >= 0) ? g_virtRules[idx].targetW : lpFileName;
    return g_origGetFileAttributesW(usePath);
}

BOOL WINAPI Hook_GetFileAttributesExA(LPCSTR lpFileName, GET_FILEEX_INFO_LEVELS fInfoLevelId, LPVOID lpFileInformation) {
    int idx = MatchVirtRuleA(lpFileName);
    const char* usePath = (idx >= 0) ? g_virtRules[idx].targetA : lpFileName;
    return g_origGetFileAttributesExA(usePath, fInfoLevelId, lpFileInformation);
}

BOOL WINAPI Hook_GetFileAttributesExW(LPCWSTR lpFileName, GET_FILEEX_INFO_LEVELS fInfoLevelId, LPVOID lpFileInformation) {
    int idx = MatchVirtRuleW(lpFileName);
    LPCWSTR usePath = (idx >= 0) ? g_virtRules[idx].targetW : lpFileName;
    return g_origGetFileAttributesExW(usePath, fInfoLevelId, lpFileInformation);
}

void FlushVirtualRedirectLogs() {
    int seenN = std::min(g_seenDataCount.load(std::memory_order_acquire), MAX_SEEN_DATA_PATHS);
    int flushed = g_seenDataFlushed.load(std::memory_order_relaxed);
    while (flushed < seenN) {
        if (g_seenDataPaths[flushed][0]) {
            AdapterLog(std::string("[Stream] Observed open: ") + g_seenDataPaths[flushed]);
        }
        ++flushed;
    }
    g_seenDataFlushed.store(flushed, std::memory_order_relaxed);

    int count = g_virtRuleCount.load(std::memory_order_acquire);
    for (int i = 0; i < count; ++i) {
        uint32_t h = g_virtRules[i].hits.load(std::memory_order_relaxed);
        if (h > 0 && !g_virtRules[i].logged.exchange(true)) {
            AdapterLog(std::string("[Stream] Redirected '") + g_virtRules[i].suffix + "' -> " +
                       g_virtRules[i].targetA + " (hits=" + std::to_string(h) + ")");
        }
    }
}

void InstallVirtualCacheRedirects(const std::string& cacheDir) {
    if (cacheDir.empty()) {
        AdapterLog("[Stream] Virtual cache redirect skipped: empty cacheDir");
        return;
    }
    std::error_code ec;
    std::filesystem::path mergedDir = std::filesystem::path(cacheDir) / "_fourm_merged";
    if (!std::filesystem::exists(mergedDir, ec) || !std::filesystem::is_directory(mergedDir, ec)) {
        AdapterLog("[Stream] Virtual cache redirect skipped: missing " + mergedDir.string());
        return;
    }

    std::pair<const char*, const char*> mappings[] = {
        {"common\\data\\vehicles.ide", "vehicles.ide"},
        {"common\\data\\handling.dat", "handling.dat"},
        {"common\\data\\carcols.dat", "carcols.dat"},
        {"common\\data\\images.txt", "images.txt"},
        {"pc\\models\\cdimages\\fourm_addons.img", "fourm_addons.img"},
    };
    int added = 0;
    g_virtRuleCount.store(0, std::memory_order_release);
    for (const auto& [suffix, fname] : mappings) {
        std::filesystem::path target = mergedDir / fname;
        uint64_t fsz = std::filesystem::file_size(target, ec);
        if (ec || !std::filesystem::exists(target, ec) || fsz == 0) continue;
        std::string ta = target.string();
        std::wstring tw = target.wstring();
        if (ta.size() >= MAX_PATH || tw.size() >= MAX_PATH) continue;
        auto& rule = g_virtRules[added];
        std::memset(rule.suffix, 0, sizeof(rule.suffix));
        std::memset(rule.targetA, 0, sizeof(rule.targetA));
        std::memset(rule.targetW, 0, sizeof(rule.targetW));
        rule.suffixLen = std::strlen(suffix);
        std::memcpy(rule.suffix, suffix, rule.suffixLen);
        std::memcpy(rule.targetA, ta.c_str(), ta.size() + 1);
        std::memcpy(rule.targetW, tw.c_str(), (tw.size() + 1) * sizeof(wchar_t));
        rule.hits.store(0, std::memory_order_relaxed);
        rule.logged.store(false, std::memory_order_relaxed);
        ++added;
    }
    g_virtRuleCount.store(added, std::memory_order_release);

    if (added == 0 || g_virtPathHooksInstalled) {
        AdapterLog("[Stream] Virtual cache redirect updated: added=" + std::to_string(added) +
                   " installed=" + std::to_string(g_virtPathHooksInstalled));
        return;
    }

    // Directly patch GTAIV.exe 1.0.7.0 PE Import Address Table slots (verified against 1.0.7.0 IAT)
    // so zero MinHook stub/loader-lock edge cases can block CreateFileA/W or GetFileAttributesA/W.
    HMODULE hMain = GetModuleHandleW(nullptr);
    uintptr_t gtaBase = reinterpret_cast<uintptr_t>(hMain);
    auto patchIatSlot = [&](uintptr_t rva, void* hookFn, void** outOrig) -> bool {
        if (!MatchesInstalled1070(hMain)) return false;
        auto* slot = reinterpret_cast<uintptr_t*>(gtaBase + rva);
        uintptr_t cur = *slot;
        if (!cur || cur == reinterpret_cast<uintptr_t>(hookFn)) return false;
        DWORD prot = 0;
        if (!VirtualProtect(slot, sizeof(uintptr_t), PAGE_READWRITE, &prot)) return false;
        *outOrig = reinterpret_cast<void*>(cur);
        *slot = reinterpret_cast<uintptr_t>(hookFn);
        VirtualProtect(slot, sizeof(uintptr_t), prot, &prot);
        return true;
    };

    int iatPatched = 0;
    if (patchIatSlot(0x94D1CC, reinterpret_cast<void*>(&Hook_CreateFileA), reinterpret_cast<void**>(&g_origCreateFileA))) ++iatPatched;
    if (patchIatSlot(0x94D2D4, reinterpret_cast<void*>(&Hook_CreateFileW), reinterpret_cast<void**>(&g_origCreateFileW))) ++iatPatched;
    if (patchIatSlot(0x94D210, reinterpret_cast<void*>(&Hook_GetFileAttributesA), reinterpret_cast<void**>(&g_origGetFileAttributesA))) ++iatPatched;
    if (patchIatSlot(0x94D2C4, reinterpret_cast<void*>(&Hook_GetFileAttributesW), reinterpret_cast<void**>(&g_origGetFileAttributesW))) ++iatPatched;

    g_virtPathHooksInstalled = (iatPatched > 0);
    AdapterLog("[Stream] Virtual cache redirects active (IAT=" + std::to_string(iatPatched) + "/4, lock-free) for " +
               std::to_string(added) + " addon files from " + mergedDir.string() + " (GTA IV game folder untouched)");
}

void TryRegisterEarlyCacheFromConnectJson() {
    wchar_t exePath[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) return;
    std::filesystem::path cfgPath = std::filesystem::path(exePath).parent_path() / "fourm_connect.json";
    std::ifstream cf(cfgPath);
    if (!cf.is_open()) {
        AdapterLog("[Stream] Early cache check: failed to open " + cfgPath.string());
        return;
    }
    std::string text((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
    auto keyPos = text.find("\"cacheDir\"");
    if (keyPos == std::string::npos) {
        AdapterLog("[Stream] Early cache check: no cacheDir key in fourm_connect.json");
        return;
    }
    auto colon = text.find(':', keyPos);
    auto q1 = text.find('"', colon);
    auto q2 = text.find('"', q1 + 1);
    while (q2 != std::string::npos && text[q2 - 1] == '\\') {
        q2 = text.find('"', q2 + 1);
    }
    if (q1 == std::string::npos || q2 == std::string::npos || q2 <= q1 + 1) {
        AdapterLog("[Stream] Early cache check: cacheDir empty in fourm_connect.json, checking DLL sibling cache/");
        // Fallback: locate <FourMClient.dll dir>\cache\<any>\_fourm_merged directly!
        HMODULE selfMod = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(&TryRegisterEarlyCacheFromConnectJson), &selfMod) && selfMod) {
            wchar_t dllBuf[MAX_PATH] = {};
            if (GetModuleFileNameW(selfMod, dllBuf, MAX_PATH)) {
                std::error_code ec;
                std::filesystem::path cBase = std::filesystem::path(dllBuf).parent_path() / "cache";
                if (std::filesystem::is_directory(cBase, ec)) {
                    for (const auto& ent : std::filesystem::directory_iterator(cBase, ec)) {
                        if (ent.is_directory(ec) && std::filesystem::is_directory(ent.path() / "_fourm_merged", ec)) {
                            std::string found = ent.path().string();
                            AdapterLog("[Stream] Early cache fallback found: " + found);
                            InstallVirtualCacheRedirects(found);
                            GTAIVAdapter::RegisterStreamedAssets(found);
                            return;
                        }
                    }
                }
            }
        }
        return;
    }
    std::string raw = text.substr(q1 + 1, q2 - q1 - 1);
    std::string cacheDir;
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            cacheDir.push_back(raw[++i]);
        } else {
            cacheDir.push_back(raw[i]);
        }
    }
    if (!cacheDir.empty()) {
        InstallVirtualCacheRedirects(cacheDir);
        GTAIVAdapter::RegisterStreamedAssets(cacheDir);
    }
}

uintptr_t g_atPoolRetAddr = 0;

int __cdecl ShouldDoubleAtPoolSize(const char* name) {
    if (!name) return 0;
    return (std::strcmp(name, "VehicleStruct") == 0 ||
            std::strcmp(name, "Task") == 0 ||
            std::strcmp(name, "TxdStore") == 0 ||
            std::strcmp(name, "BoundsStore") == 0 ||
            std::strcmp(name, "DrawblDictStore") == 0 ||
            std::strcmp(name, "PhysicsStore") == 0 ||
            std::strcmp(name, "EntryInfoNodes") == 0 ||
            std::strcmp(name, "PtrNode Double") == 0) ? 1 : 0;
}

void __declspec(naked) Hook_atPool_Ctor() {
    __asm {
        mov ecx, [esp + 16]
        push eax
        push edx
        push ecx
        call ShouldDoubleAtPoolSize
        add esp, 4
        test eax, eax
        pop edx
        pop eax
        jz short no_dbl
        shl edi, 1
    no_dbl:
        mov ecx, edi
        imul ecx, eax
        push ecx
        jmp dword ptr [g_atPoolRetAddr]
    }
}

} // namespace

void GTAIVAdapter::RegisterStreamedAssets(const std::string& cacheDir) {
    if (cacheDir.empty()) return;
    std::error_code ec;
    std::filesystem::path root(cacheDir);
    if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) return;

    size_t beforeCount = 0;
    {
        std::lock_guard<std::mutex> lk(g_streamOverrideMutex);
        beforeCount = g_streamOverrides.size();
    }

    for (const auto& resEntry : std::filesystem::directory_iterator(root, ec)) {
        if (!resEntry.is_directory(ec)) continue;
        std::filesystem::path streamDir = resEntry.path() / "stream";
        if (!std::filesystem::exists(streamDir, ec) || !std::filesystem::is_directory(streamDir, ec)) continue;
        for (const auto& asset : std::filesystem::recursive_directory_iterator(streamDir, ec)) {
            if (!asset.is_regular_file(ec)) continue;
            RegisterStreamedAssetFile(asset.path());
        }
    }

    size_t afterCount = 0;
    {
        std::lock_guard<std::mutex> lk(g_streamOverrideMutex);
        afterCount = g_streamOverrides.size();
    }
    if (afterCount > 0) {
        AdapterLog("[Stream] Registered " + std::to_string(afterCount) +
                   " custom streamed assets (+" + std::to_string(afterCount >= beforeCount ? afterCount - beforeCount : 0) +
                   ") from " + cacheDir);
    }
}

void GTAIVAdapter::ApplyEarlyPatches() {
    HMODULE hMod = GetModuleHandleW(nullptr);
    if (!MatchesInstalled1070(hMod)) return;
    uintptr_t base = reinterpret_cast<uintptr_t>(hMod);

    wchar_t exeName[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeName, MAX_PATH);
    if (wcsstr(exeName, L"GTAIV.exe") == nullptr && wcsstr(exeName, L"gtaiv.exe") == nullptr) {
        return;
    }

    // 1.0.7.0 RVA = IDA_ADDR - 0x400000
    // Disable single-player story script 'main.sco' (IDA 0x809A8A -> RVA 0x409A8A: je -> jne)
    auto* mainScoPatch = reinterpret_cast<uint8_t*>(base + 0x409A8A);
    DWORD oldProt = 0;
    if (VirtualProtect(mainScoPatch, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
        if (*mainScoPatch == 0x74) {
            *mainScoPatch = 0x75;
            AdapterLog("[Adapter] Disabled main.sco single-player missions (0x409A8A)");
        } else if (*mainScoPatch == 0x75) {
            AdapterLog("[Adapter] main.sco already patched (0x75 at 0x409A8A)");
        } else {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "[Adapter] main.sco byte at base(0x%08X)+0x409A8A is 0x%02X",
                          static_cast<unsigned int>(base), *mainScoPatch);
            AdapterLog(buf);
        }
        VirtualProtect(mainScoPatch, 1, oldProt, &oldProt);
    } else {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "[Adapter] VirtualProtect failed at base(0x%08X)+0x409A8A err=%lu",
                      static_cast<unsigned int>(base), GetLastError());
        AdapterLog(buf);
    }

    // Always start a new multiplayer game (IDA 0x5B0311 -> RVA 0x1B0311: je +0xA8 -> jmp +0xA9; nop)
    auto* newGamePatch = reinterpret_cast<uint8_t*>(base + 0x1B0311);
    if (VirtualProtect(newGamePatch, 6, PAGE_EXECUTE_READWRITE, &oldProt)) {
        if (newGamePatch[0] == 0x0F && newGamePatch[1] == 0x84 &&
            newGamePatch[2] == 0xA8 && newGamePatch[3] == 0x00) {
            newGamePatch[0] = 0xE9;
            newGamePatch[1] = 0xA9;
            newGamePatch[2] = 0x00;
            newGamePatch[3] = 0x00;
            newGamePatch[4] = 0x00;
            newGamePatch[5] = 0x90;
            AdapterLog("[Adapter] Enabled always-new-game patch (0x1B0311)");
        }
        VirtualProtect(newGamePatch, 6, oldProt, &oldProt);
    }

    // Remove initial loading screens (Legal, R*, etc.)
    g_gtaBase = base;
    TryRegisterEarlyCacheFromConnectJson();
    InstallPackfileStreamingHooks(base);
    auto* rmLoadCall = reinterpret_cast<uint8_t*>(base + 0x024B26);
    if (VirtualProtect(rmLoadCall, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
        if (rmLoadCall[0] == 0xE8) {
            intptr_t rel = reinterpret_cast<intptr_t>(&Hooked_RemoveInitialLoadingScreens) -
                           (reinterpret_cast<intptr_t>(rmLoadCall) + 5);
            std::memcpy(rmLoadCall + 1, &rel, 4);
            AdapterLog("[Adapter] Hooked RemoveInitialLoadingScreens (0x024B26)");
        }
        VirtualProtect(rmLoadCall, 5, oldProt, &oldProt);
    }
    ClearInitialLoadingScreens();

    // Skip main menu #1 (1.0.7.0 IDA 0x857133 -> RVA 0x457133)
    auto* skipMenuByte = reinterpret_cast<uint8_t*>(base + 0x457133);
    if (VirtualProtect(skipMenuByte, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
        *skipMenuByte = 0xE0;
        VirtualProtect(skipMenuByte, 1, oldProt, &oldProt);
        AdapterLog("[Adapter] Enabled main-menu skip patch (0x457133)");
    }

    // Disable long sleep in CGame::Run (0x401835 -> RVA 0x001835)
    auto* runSleep = reinterpret_cast<uint32_t*>(base + 0x001835);
    if (VirtualProtect(runSleep, 4, PAGE_EXECUTE_READWRITE, &oldProt)) {
        if (*runSleep == 5000) *runSleep = 1;
        VirtualProtect(runSleep, 4, oldProt, &oldProt);
    }

    // Keep CTimer::m_UserPause = 0 at all times (1.0.7.0).
    // Note: 0x021342 / 0x0213AA are applied AFTER first OnGameTick so STARTING A NEW GAME finishes loading.
    int pausePatches = 0;
    // 0x02154F: mov dl, [0x018A81AF] -> xor dl, dl; nop x4 (always write CTimer::m_UserPause = 0)
    auto* pUserPauseW1 = reinterpret_cast<uint8_t*>(base + 0x02154F);
    if (pUserPauseW1[0] == 0x8A && pUserPauseW1[1] == 0x15 &&
        VirtualProtect(pUserPauseW1, 6, PAGE_EXECUTE_READWRITE, &oldProt)) {
        pUserPauseW1[0] = 0x30; pUserPauseW1[1] = 0xD2;
        pUserPauseW1[2] = 0x90; pUserPauseW1[3] = 0x90; pUserPauseW1[4] = 0x90; pUserPauseW1[5] = 0x90;
        VirtualProtect(pUserPauseW1, 6, oldProt, &oldProt);
        ++pausePatches;
    }
    // 0x0217B2: mov al, [0x018A81AF] -> xor al, al; nop x3
    auto* pUserPauseW2 = reinterpret_cast<uint8_t*>(base + 0x0217B2);
    if (pUserPauseW2[0] == 0xA0 &&
        VirtualProtect(pUserPauseW2, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
        pUserPauseW2[0] = 0x30; pUserPauseW2[1] = 0xC0;
        pUserPauseW2[2] = 0x90; pUserPauseW2[3] = 0x90; pUserPauseW2[4] = 0x90;
        VirtualProtect(pUserPauseW2, 5, oldProt, &oldProt);
        ++pausePatches;
    }
    // 0x021392: je +0x10 -> nop; nop (never pause game simulation when window loses focus in windowed mode)
    auto* pUnfocusPause = reinterpret_cast<uint8_t*>(base + 0x021392);
    if (pUnfocusPause[-6] == 0x38 && pUnfocusPause[-5] == 0x1D &&
        pUnfocusPause[0] == 0x74 && pUnfocusPause[1] == 0x10 &&
        VirtualProtect(pUnfocusPause, 2, PAGE_EXECUTE_READWRITE, &oldProt)) {
        pUnfocusPause[0] = 0x90;
        pUnfocusPause[1] = 0x90;
        VirtualProtect(pUnfocusPause, 2, oldProt, &oldProt);
        ++pausePatches;
    }
    AdapterLog("[Adapter] Disabled CTimer::m_UserPause freeze (" + std::to_string(pausePatches) + "/3 early patches applied)");

    // Native GTA IV pause menu / Map rendering & backdrops left completely unmodified
    // so the 2D Liberty City Map tiles, radar, waypoints, and Settings pages work 100% natively.

    // GTA V-style 0-ammo weapon persistence (1.0.7.0 CPedWeapons):
    // 0x005AA80A: SelectSlot skips RemoveSlot/Unarmed when ammo == 0 (jnz +9 -> jmp +9)
    auto* pKeepEmptySlot = reinterpret_cast<uint8_t*>(base + 0x005AA80A);
    if (pKeepEmptySlot[-3] == 0x66 && pKeepEmptySlot[-2] == 0x85 && pKeepEmptySlot[-1] == 0xC0 &&
        pKeepEmptySlot[0] == 0x75 && pKeepEmptySlot[1] == 0x09 &&
        VirtualProtect(pKeepEmptySlot, 2, PAGE_EXECUTE_READWRITE, &oldProt)) {
        pKeepEmptySlot[0] = 0xEB;
        VirtualProtect(pKeepEmptySlot, 2, oldProt, &oldProt);
        AdapterLog("[Adapter] Patched CPedWeapons::SelectSlot to keep 0-ammo guns equipped (0x5AA80A)");
    }
    // 0x005AA0E2: NextWeapon allows selecting owned 0-ammo firearms
    auto* pNextEmpty = reinterpret_cast<uint8_t*>(base + 0x005AA0E2);
    if (pNextEmpty[-3] == 0x66 && pNextEmpty[-2] == 0x85 && pNextEmpty[-1] == 0xC0 &&
        pNextEmpty[0] == 0x75 && pNextEmpty[1] == 0x19 &&
        VirtualProtect(pNextEmpty, 2, PAGE_EXECUTE_READWRITE, &oldProt)) {
        pNextEmpty[0] = 0xEB;
        VirtualProtect(pNextEmpty, 2, oldProt, &oldProt);
    }
    // 0x005AA155: PrevWeapon allows selecting owned 0-ammo firearms
    auto* pPrevEmpty = reinterpret_cast<uint8_t*>(base + 0x005AA155);
    if (pPrevEmpty[-3] == 0x66 && pPrevEmpty[-2] == 0x85 && pPrevEmpty[-1] == 0xC0 &&
        pPrevEmpty[0] == 0x75 && pPrevEmpty[1] == 0x06 &&
        VirtualProtect(pPrevEmpty, 2, PAGE_EXECUTE_READWRITE, &oldProt)) {
        pPrevEmpty[0] = 0xEB;
        VirtualProtect(pPrevEmpty, 2, oldProt, &oldProt);
    }
    // Keep 0-ammo firearms equipped & holstered cleanly instead of auto-unequipping/throwing or
    // detaching CObjects mid-air during weapon scroll:
    g_addrGetEncInt = base + 0x047370;
    auto patchAmmoKeepCall = [&](uintptr_t callRva, uint8_t b3, uint8_t b2, uint8_t b1) -> bool {
        auto* p = reinterpret_cast<uint8_t*>(base + callRva);
        if (p[-3] != b3 || p[-2] != b2 || p[-1] != b1 || p[0] != 0xE8) return false;
        int32_t origRel = 0;
        std::memcpy(&origRel, p + 1, 4);
        const uintptr_t origTarget = reinterpret_cast<uintptr_t>(p + 5) + static_cast<intptr_t>(origRel);
        if (origTarget != g_addrGetEncInt) return false;
        DWORD prot = 0;
        if (!VirtualProtect(p, 5, PAGE_EXECUTE_READWRITE, &prot)) return false;
        int32_t newRel = static_cast<int32_t>(
            reinterpret_cast<intptr_t>(&Hooked_GetTotalAmmoKeepFirearm) -
            static_cast<intptr_t>(reinterpret_cast<uintptr_t>(p) + 5));
        std::memcpy(p + 1, &newRel, 4);
        VirtualProtect(p, 5, prot, &prot);
        return true;
    };
    int emptyWeaponPatches = 0;
    if (patchAmmoKeepCall(0x006619A1, 0x83, 0xC1, 0x60)) ++emptyWeaponPatches; // CTaskComplexGun out-of-ammo unequip/abort
    if (patchAmmoKeepCall(0x00680B7D, 0x8D, 0x48, 0x60)) ++emptyWeaponPatches; // CPed weapon usability check -> SelectSlot(9)
    if (patchAmmoKeepCall(0x00694851, 0x8D, 0x4F, 0x60)) ++emptyWeaponPatches; // CTaskSimpleGun::ProcessPed case 20 -> SelectSlot(7)
    if (patchAmmoKeepCall(0x0069A010, 0x8D, 0x4D, 0x60)) ++emptyWeaponPatches; // CTaskComplexCombat 0x3ED -> SelectSlot(9)

    // CTaskSimpleSwapWeapon::MakeAbortable (0x6A691C): always holster via 0x5ABF00 -> DestroyWeaponObj
    // instead of calling 0x5AB940 DropWeapon (which leaves detached CObject guns floating in air).
    auto* pSwapAbort = reinterpret_cast<uint8_t*>(base + 0x006A691C);
    if (pSwapAbort[-2] == 0x85 && pSwapAbort[-1] == 0xC0 &&
        pSwapAbort[0] == 0x75 && pSwapAbort[1] == 0x10 &&
        pSwapAbort[2] == 0x83 && pSwapAbort[3] == 0xFB && pSwapAbort[4] == 0x01 &&
        VirtualProtect(pSwapAbort, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
        *pSwapAbort = 0xEB;
        VirtualProtect(pSwapAbort, 1, oldProt, &oldProt);
        ++emptyWeaponPatches;
    }
    // CTaskSimpleSwapWeapon anim selector (0x6A6D8B): play normal holster clip (0xCD/0xCE) instead of
    // empty-drop clip (0xCF/0xD0) so anim events clean up via 0x5ABF00 instead of 0x5AB940 DropWeapon.
    auto* pSwapAnim = reinterpret_cast<uint8_t*>(base + 0x006A6D8B);
    if (pSwapAnim[-4] == 0x85 && pSwapAnim[-3] == 0xC0 &&
        pSwapAnim[-2] == 0x8B && pSwapAnim[-1] == 0xCF &&
        pSwapAnim[0] == 0x75 && pSwapAnim[1] == 0x12 &&
        VirtualProtect(pSwapAnim, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
        *pSwapAnim = 0xEB;
        VirtualProtect(pSwapAnim, 1, oldProt, &oldProt);
        ++emptyWeaponPatches;
    }
    AdapterLog("[Adapter] Applied " + std::to_string(emptyWeaponPatches) + "/6 0-ammo firearm hold & swap cleanup patches");

    // Prevent crashes on player connect (ped intelligence & vehicle crash fixes from IVMultiplayer)
    if (*reinterpret_cast<uint8_t*>(base + 0x415380) == 0x8B) InstallRelJmp(base + 0x415380, base + 0x4153D4);
    if (*reinterpret_cast<uint8_t*>(base + 0x225F15) == 0x8B) InstallRelJmp(base + 0x225F15, base + 0x225F1D);
    if (*reinterpret_cast<uint8_t*>(base + 0x72B24D) == 0x74) InstallRelJmp(base + 0x72B24D, base + 0x72B259);
    if (*reinterpret_cast<uint8_t*>(base + 0x8BA1F0) == 0x56) InstallRelJmp(base + 0x8BA1F0, base + 0x8BA230);

    // Disable startup/runtime modded-resource check (prevents EFC22 when main.sco / scripts are modified)
    auto* resFlag = reinterpret_cast<uint8_t*>(base + 0xD9DB14);
    if (VirtualProtect(resFlag, 1, PAGE_READWRITE, &oldProt)) {
        *resFlag = 1;
        VirtualProtect(resFlag, 1, oldProt, &oldProt);
    }
    if (*reinterpret_cast<uint8_t*>(base + 0x5E2E30) == 0x55) InstallRelJmp(base + 0x5E2E30, base + 0x5E2FFB);
    if (*reinterpret_cast<uint8_t*>(base + 0x8A76E0) == 0x55) InstallRelJmp(base + 0x8A76E0, base + 0x8A79C9);
    if (*reinterpret_cast<uint8_t*>(base + 0x046970) == 0x56) InstallRelJmp(base + 0x046970, base + 0x046AFF);
    if (*reinterpret_cast<uint8_t*>(base + 0x1A8CB0) == 0x81) InstallRelJmp(base + 0x1A8CB0, base + 0x1A9361);

    // Runtime nomemrestrict / VRAM cap bypass for large custom .wft/.wtd vehicle packs (1.0.7.0)
    auto* memRestrictArg = reinterpret_cast<uint32_t*>(base + 0xC8BD94);
    if (VirtualProtect(memRestrictArg, 4, PAGE_READWRITE, &oldProt)) {
        *memRestrictArg = 1;
        VirtualProtect(memRestrictArg, 4, oldProt, &oldProt);
    }
    auto* memRestrictFlag = reinterpret_cast<uint32_t*>(base + 0xCC4364);
    if (VirtualProtect(memRestrictFlag, 4, PAGE_READWRITE, &oldProt)) {
        *memRestrictFlag = 1;
        VirtualProtect(memRestrictFlag, 4, oldProt, &oldProt);
    }

    // Streaming & entity CPool expansion (verified offsets in GTAIV.exe 1.0.7.0)
    int poolExpanded = 0;
    auto* pVehStructLimit = reinterpret_cast<uint8_t*>(base + 0x7EA870);
    if (pVehStructLimit[0] == 0x6A && pVehStructLimit[1] == 0x32 &&
        VirtualProtect(pVehStructLimit + 1, 1, PAGE_EXECUTE_READWRITE, &oldProt)) {
        pVehStructLimit[1] = 0x78; // 50 -> 120 VehicleStruct slots
        VirtualProtect(pVehStructLimit + 1, 1, oldProt, &oldProt);
        ++poolExpanded;
    }
    auto patchPoolImm32 = [&](uintptr_t rva, uint32_t expected, uint32_t expanded) {
        auto* p = reinterpret_cast<uint8_t*>(base + rva);
        if (p[0] != 0x68) return;
        uint32_t cur = 0;
        std::memcpy(&cur, p + 1, 4);
        if (cur != expected) return;
        DWORD prot = 0;
        if (VirtualProtect(p + 1, 4, PAGE_EXECUTE_READWRITE, &prot)) {
            std::memcpy(p + 1, &expanded, 4);
            VirtualProtect(p + 1, 4, prot, &prot);
            ++poolExpanded;
        }
    };
    patchPoolImm32(0x5D43B8, 140,   280);    // Vehicles: 140 -> 280
    patchPoolImm32(0x4E3968, 1300,  2600);   // Object: 1300 -> 2600
    patchPoolImm32(0x628C68, 1200,  2400);   // Task: 1200 -> 2400
    patchPoolImm32(0x7534B5, 80000, 120000); // PtrNode Single: 80000 -> 120000
    patchPoolImm32(0x7534F5, 16000, 28000);  // PtrNode Double: 16000 -> 28000
    patchPoolImm32(0x8796D5, 16000, 28000);  // EntryInfoNodes: 16000 -> 28000
    patchPoolImm32(0x872F95, 4760,  8192);   // phInstGta: 4760 -> 8192
    patchPoolImm32(0x872FD8, 1004,  2048);   // fragInstGta: 1004 -> 2048

    // Expand all 24 CModelInfoStore::ms_* CDataStore limits (Store[4] = ms_vehicleModels: 205 -> 410).
    struct CDataStoreRaw {
        uint32_t nSize;
        uint32_t nAllocated;
        uint32_t pData;
    };
    const auto* storeRef = reinterpret_cast<const uint8_t*>(base + 0x58B11F);
    if (storeRef[0] == 0x8B && storeRef[1] == 0xC8 && storeRef[7] == 0xB9) {
        uint32_t storeArrPtr = 0;
        std::memcpy(&storeArrPtr, storeRef + 8, 4);
        auto* stores = reinterpret_cast<CDataStoreRaw*>(static_cast<uintptr_t>(storeArrPtr));
        if (stores && stores[4].nSize == 205 && stores[4].nAllocated == 0) {
            for (int i = 0; i < 24; ++i) {
                stores[i].nSize *= 2;
            }
            ++poolExpanded;
        }
    }

    // Inline hook on atPool constructor (1.0.7.0 RVA 0x872F1C: 8B CF 0F AF C8 51) to double key streaming pools.
    auto* atPoolSite = reinterpret_cast<uint8_t*>(base + 0x872F1C);
    if (!g_atPoolRetAddr &&
        atPoolSite[0] == 0x8B && atPoolSite[1] == 0xCF &&
        atPoolSite[2] == 0x0F && atPoolSite[3] == 0xAF &&
        atPoolSite[4] == 0xC8 && atPoolSite[5] == 0x51) {
        g_atPoolRetAddr = base + 0x872F22;
        DWORD prot = 0;
        if (VirtualProtect(atPoolSite, 6, PAGE_EXECUTE_READWRITE, &prot)) {
            intptr_t rel = reinterpret_cast<intptr_t>(&Hook_atPool_Ctor) - (reinterpret_cast<intptr_t>(atPoolSite) + 5);
            atPoolSite[0] = 0xE9;
            std::memcpy(atPoolSite + 1, &rel, 4);
            atPoolSite[5] = 0x90;
            VirtualProtect(atPoolSite, 6, prot, &prot);
            ++poolExpanded;
        }
    }

    // Expand aHandlingLines (160 -> 320 standard, 40 -> 80 bike/flying/boat) by relocating all 35 .text xrefs cleanly.
    const auto* limSite = reinterpret_cast<const uint8_t*>(base + 0x940EA6);
    if (limSite[0] == 0xBE && limSite[1] == 0x9F && limSite[2] == 0x00 && limSite[3] == 0x00 && limSite[4] == 0x00) {
        const uint32_t oldStd = static_cast<uint32_t>(base + 0x11E3BF0);
        const uint32_t oldBike = oldStd + 0x110u * 160u;
        const uint32_t oldFly = oldBike + 0x40u * 40u;
        const uint32_t oldBoat = oldFly + 0x60u * 40u;
        const uint32_t stdTargets[4] = {oldStd, oldStd + 0xF8u, oldStd + 0xFCu, oldStd + 0x100u};
        const uint32_t bikeTargets[2] = {oldBike, oldBike + 0xFCu};

        struct PatchRef { uint8_t* addr; uint32_t newVal; };
        std::vector<PatchRef> stdRefs, bikeRefs, flyRefs, boatRefs;
        auto* textBegin = reinterpret_cast<uint8_t*>(base + 0x1000);
        auto* textEnd = reinterpret_cast<uint8_t*>(base + 0x94C000 - 4);
        constexpr size_t totalBytes = (0x110u * 320u) + (0x40u * 80u) + (0x60u * 80u) + (0xE0u * 80u);
        auto* newBuf = static_cast<uint8_t*>(VirtualAlloc(nullptr, totalBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (newBuf) {
            const uint32_t newStd = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(newBuf));
            const uint32_t newBike = newStd + 0x110u * 320u;
            const uint32_t newFly = newBike + 0x40u * 80u;
            const uint32_t newBoat = newFly + 0x60u * 80u;

            for (uint8_t* p = textBegin; p <= textEnd; ++p) {
                uint32_t val = 0;
                std::memcpy(&val, p, 4);
                for (int k = 0; k < 4; ++k) {
                    if (val == stdTargets[k]) stdRefs.push_back({p, newStd + (stdTargets[k] - oldStd)});
                }
                for (int k = 0; k < 2; ++k) {
                    if (val == bikeTargets[k]) bikeRefs.push_back({p, newBike + (bikeTargets[k] - oldBike)});
                }
                if (val == oldFly) flyRefs.push_back({p, newFly});
                if (val == oldBoat) boatRefs.push_back({p, newBoat});
            }

            if (stdRefs.size() == 18 && bikeRefs.size() == 7 && flyRefs.size() == 5 && boatRefs.size() == 5) {
                auto applyRefs = [](const std::vector<PatchRef>& refs) {
                    for (const auto& r : refs) {
                        DWORD pr = 0;
                        if (VirtualProtect(r.addr, 4, PAGE_EXECUTE_READWRITE, &pr)) {
                            std::memcpy(r.addr, &r.newVal, 4);
                            VirtualProtect(r.addr, 4, pr, &pr);
                        }
                    }
                };
                applyRefs(stdRefs);
                applyRefs(bikeRefs);
                applyRefs(flyRefs);
                applyRefs(boatRefs);

                auto writeImm32 = [&](uintptr_t rva, uint32_t val) {
                    auto* ptr = reinterpret_cast<uint8_t*>(base + rva);
                    DWORD pr = 0;
                    if (VirtualProtect(ptr, 4, PAGE_EXECUTE_READWRITE, &pr)) {
                        std::memcpy(ptr, &val, 4);
                        VirtualProtect(ptr, 4, pr, &pr);
                    }
                };
                writeImm32(0x940EA7, 319); // BE 9F 00 00 00 -> 319 (320 standard handling entries)
                for (uintptr_t rva : {uintptr_t(0x940EC7), uintptr_t(0x940EE7), uintptr_t(0x940F07)}) {
                    auto* ptr = reinterpret_cast<uint8_t*>(base + rva);
                    if (ptr[-1] == 0xBE || ptr[-1] == 0xBF || ptr[-1] == 0xBA) {
                        uint32_t cur = 0;
                        std::memcpy(&cur, ptr, 4);
                        if (cur == 39) writeImm32(rva, 79);
                    }
                }
                for (uintptr_t nRva : {uintptr_t(0x571C75), uintptr_t(0x571CD5), uintptr_t(0x571D35)}) {
                    auto* ptr = reinterpret_cast<uint8_t*>(base + nRva);
                    if (ptr[0] == 0x7D && VirtualProtect(ptr, 2, PAGE_EXECUTE_READWRITE, &oldProt)) {
                        ptr[0] = 0x90;
                        ptr[1] = 0x90;
                        VirtualProtect(ptr, 2, oldProt, &oldProt);
                    }
                }
                ++poolExpanded;
            } else {
                VirtualFree(newBuf, 0, MEM_RELEASE);
            }
        }
    }

    AdapterLog("[Adapter] Expanded GTAIV 1.0.7.0 streaming, ModelInfo & handling pools (" + std::to_string(poolExpanded) + "/12)");
}

const char* GTAIVAdapter::GetCurrentSyncPhase() {
    return g_syncPhase ? g_syncPhase : "unknown";
}

uint32_t GTAIVAdapter::GetLastNativeHash() {
    return g_lastNativeHash.load(std::memory_order_relaxed);
}

bool GTAIVAdapter::IsInsideSehGuard() {
    return g_sehGuardDepth > 0;
}

void GTAIVAdapter::RecordNativeTrace(uint32_t hash) {
    g_lastNativeHash.store(hash, std::memory_order_relaxed);
}

void GTAIVAdapter::SetCurrentLuaResource(const char* name) {
    const char* src = (name && *name) ? name : "none";
    size_t n = 0;
    while (n < sizeof(g_activeLuaResource) - 1 && src[n]) {
        g_activeLuaResource[n] = src[n];
        ++n;
    }
    g_activeLuaResource[n] = '\0';
}

const char* GTAIVAdapter::GetCurrentLuaResource() {
    return g_activeLuaResource[0] ? g_activeLuaResource : "none";
}

bool GTAIVAdapter::InstallHooks() {
    if (MH_Initialize() != MH_OK && MH_Initialize() != MH_ERROR_ALREADY_INITIALIZED) {
        return false;
    }

    wchar_t exeName[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exeName, MAX_PATH);
    bool isGta = (wcsstr(exeName, L"GTAIV.exe") != nullptr || wcsstr(exeName, L"gtaiv.exe") != nullptr);

    if (isGta) {
        AdapterLog("[Adapter] GTAIV detected, version=" + GetGameVersionString());
        if (version_ == GameVersion::IV_1070) {
            ApplyEarlyPatches();
            g_gtaBase = baseAddr_;

            // Leave CRenderPhase menu check (0x0063B4AC) completely unmodified so the native 2D Map works cleanly.

            // Hook CEpisodes::IsEpisodeAvaliable (RVA 0x414810) to force normal GTA IV (episode 0, no EFLC)
            void* epAddr = reinterpret_cast<void*>(baseAddr_ + 0x414810);
            if (MH_CreateHook(epAddr, &Hooked_IsEpisodeAvailable, nullptr) == MH_OK &&
                MH_EnableHook(epAddr) == MH_OK) {
                AdapterLog("[Adapter] Hooked CEpisodes::IsEpisodeAvailable (0x414810 -> GTA IV only)");
            }

            // Hook GetRunningScriptThread (RVA 0x1A4CA0) to return our scrThread
            void* getThreadAddr = reinterpret_cast<void*>(baseAddr_ + 0x1A4CA0);
            if (MH_CreateHook(getThreadAddr, &Hooked_GetRunningScriptThread, nullptr) == MH_OK &&
                MH_EnableHook(getThreadAddr) == MH_OK) {
                AdapterLog("[Adapter] Hooked GetRunningScriptThread (0x1A4CA0)");
            }

            // Replace CALL CScriptVM::Process (RVA 0x40A092) with Hooked_ScriptProcess_IV1070
            auto* callSite = reinterpret_cast<uint8_t*>(baseAddr_ + 0x40A092);
            DWORD oldProt = 0;
            if (VirtualProtect(callSite, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
                if (callSite[0] == 0xE8) {
                    intptr_t rel = reinterpret_cast<intptr_t>(&Hooked_ScriptProcess_IV1070) -
                                   (reinterpret_cast<intptr_t>(callSite) + 5);
                    callSite[0] = 0xE8;
                    std::memcpy(callSite + 1, &rel, 4);
                    AdapterLog("[Adapter] Hooked CScriptVM::Process (0x40A092)");
                }
                VirtualProtect(callSite, 5, oldProt, &oldProt);
            }
        }
        // findNativeAddr_ will be enabled inside Hooked_ScriptProcess_IV1070 on the main game thread
        findNativeAddr_ = 0;
    }

    for (int w = 0; w < 100 && !GetModuleHandleA("d3d9.dll"); ++w) {
        Sleep(100);
    }
    AdapterLog("[Adapter] d3d9.dll loaded, creating dummy device for vtable hook...");
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) {
        AdapterLog("[Adapter] Direct3DCreate9 returned null");
        return true;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"FourMD3D9Dummy";
    RegisterClassW(&wc);
    HWND dummyHwnd = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);

    if (dummyHwnd) {
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = dummyHwnd;

        IDirect3DDevice9* dev = nullptr;
        HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dummyHwnd,
                                       D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
        if (FAILED(hr) || !dev) {
            hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, dummyHwnd,
                                   D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
        }
        if (FAILED(hr) || !dev) {
            hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, dummyHwnd,
                                   D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
        }
        if (SUCCEEDED(hr) && dev) {
            void** vtbl = *reinterpret_cast<void***>(dev);
            void* pReset = vtbl[16];
            void* pEndScene = vtbl[42];

            MH_CreateHook(pEndScene, &Hooked_EndScene, reinterpret_cast<LPVOID*>(&g_origEndScene));
            MH_CreateHook(pReset, &Hooked_Reset, reinterpret_cast<LPVOID*>(&g_origReset));
            MH_EnableHook(pEndScene);
            MH_EnableHook(pReset);
            AdapterLog("[Adapter] D3D9 EndScene/Reset hooks enabled");
            dev->Release();
        } else {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "[Adapter] D3D9 CreateDevice failed hr=0x%08lX", static_cast<unsigned long>(hr));
            AdapterLog(buf);
        }
        DestroyWindow(dummyHwnd);
    }
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    d3d->Release();
    return true;
}

bool GTAIVAdapter::Initialize() {
    if (initialized_) return true;
    DetectVersion();
    if (version_ != GameVersion::IV_1070 || !MatchesInstalled1070(GetModuleHandleW(nullptr))) {
        AdapterLog("[Core] Unsupported executable for the current hook map");
        return false;
    }
    wchar_t switchValue[2]{};
    coalesceModelRequests_ = !(GetEnvironmentVariableW(L"FOURM_COALESCE_MODEL_REQUESTS",switchValue,2)==1 &&
                               switchValue[0]==L'0');
    if (!InstallHooks()) return false;
    StartAsyncLogger();
    initialized_ = true;
    PushNotification("FourM Client initialized (" + GetGameVersionString() + ")");
    return true;
}

void GTAIVAdapter::Shutdown() {
    CloseScriptMenu();
    while(g_nuiCursorAdjust>0) { ShowCursor(FALSE); --g_nuiCursorAdjust; }
    {
        std::lock_guard<std::mutex> lock(g_d3dMutex);
        g_adapter = nullptr;
        if(g_overlayState) { g_overlayState->Release(); g_overlayState=nullptr; }
        ReleaseOverlaySurface();
    }
    if (!initialized_) {
        StopAsyncLogger();
        return;
    }
    if (g_gameHwnd && g_origWndProc) {
        SetWindowLongPtrW(g_gameHwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_origWndProc));
        g_origWndProc = nullptr;
    }
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    initialized_ = false;
    StopAsyncLogger();
}

void GTAIVAdapter::OnDeviceLost() {
    if(g_overlayState) { g_overlayState->Release(); g_overlayState=nullptr; }
    ReleaseOverlaySurface();
}

bool GTAIVAdapter::RequestAndCheckModel(uint32_t modelHash) {
    auto fnReq = ResolveNative(HASH_REQUEST_MODEL);
    auto fnHas = ResolveNative(HASH_HAS_MODEL_LOADED);
    if (!fnReq || !fnHas) return false;
    if (InvokeNativeRet<int>(fnHas, 0, modelHash) != 0) {
        modelRequests_.Loaded(modelHash);
        return true;
    }
    if (coalesceModelRequests_ && !modelRequests_.Due(modelHash,UdpSocket::NowMs())) return false;
    InvokeNativeVoid(fnReq, modelHash);
    bool loaded = (InvokeNativeRet<int>(fnHas, 0, modelHash) != 0);
    if (loaded) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "[Model] Model 0x%08X loaded immediately", modelHash);
        AdapterLog(buf);
    }
    return loaded;
}

void GTAIVAdapter::SyncRemoteEntitiesOnGameThread() {
    if (!findNativeAddr_) return;
    g_syncPhase = "drainNetOps";

    bool metaDirty = false;
    {
        std::vector<NetOp> ops;
        {
            std::lock_guard<std::mutex> lk(netInMutex_);
            ops.swap(pendingNetOps_);
        }
        uint64_t opNow = UdpSocket::NowMs();
        for (auto& op : ops) {
            switch (op.kind) {
                case NetOp::Kind::SpawnRemote: {
                    auto& h = remotePeds_[op.playerId];
                    h.pendingDelete = false;
                    h.name = std::move(op.str);
                    h.targetState = op.playerState;
                    metaDirty = true;
                    break;
                }
                case NetOp::Kind::UpdateRemote: {
                    auto it = remotePeds_.find(op.playerId);
                    if (it != remotePeds_.end()) {
                        auto& rp = it->second;
                        rp.targetState = op.playerState;
                        if (rp.authSetMs != 0) {
                            if (op.playerState.vehicleId == rp.authVehicleId && op.playerState.seatIndex == rp.authSeatIndex) {
                                rp.authSetMs = 0;
                            } else if (opNow - rp.authSetMs < 1500) {
                                rp.targetState.vehicleId = rp.authVehicleId;
                                rp.targetState.seatIndex = rp.authSeatIndex;
                                if (rp.authVehicleId != INVALID_ENTITY_ID) rp.targetState.moveFlags |= PMF_IN_VEHICLE;
                                else rp.targetState.moveFlags &= ~PMF_IN_VEHICLE;
                            } else {
                                rp.authSetMs = 0;
                            }
                        }
                    }
                    break;
                }
                case NetOp::Kind::RemoveRemote: {
                    std::erase_if(pendingShots_, [&](const auto& s) { return s.shooter == op.playerId; });
                    auto it = remotePeds_.find(op.playerId);
                    if (it != remotePeds_.end()) {
                        it->second.pendingDelete = true;
                    }
                    break;
                }
                case NetOp::Kind::CreateVeh: {
                    auto& vh = vehicles_[op.vehState.entityId];
                    vh.pendingDelete = false;
                    vh.deleteDelayTicks = 0;
                    vh.targetState = op.vehState;
                    break;
                }
                case NetOp::Kind::UpdateVeh: {
                    auto it = vehicles_.find(op.vehState.entityId);
                    if (it != vehicles_.end()) {
                        it->second.targetState = op.vehState;
                    }
                    break;
                }
                case NetOp::Kind::RemoveVeh: {
                    auto it = vehicles_.find(op.entityId);
                    if (it != vehicles_.end()) {
                        it->second.pendingDelete = true;
                        it->second.deleteDelayTicks = 30;
                    }
                    break;
                }
                case NetOp::Kind::PutInVeh: {
                    auto it = remotePeds_.find(op.playerId);
                    if (it != remotePeds_.end()) {
                        it->second.targetState.vehicleId = op.entityId;
                        it->second.targetState.seatIndex = op.seat;
                        it->second.authVehicleId = op.entityId;
                        it->second.authSeatIndex = op.seat;
                        it->second.authSetMs = op.stampMs;
                    }
                    break;
                }
                case NetOp::Kind::BindVeh: {
                    auto& vh = vehicles_[op.vehState.entityId];
                    bool sameHandle = (vh.nativeHandle == op.handle && op.handle != 0);
                    vh.nativeHandle = op.handle;
                    vh.pendingDelete = false;
                    vh.deleteDelayTicks = 0;
                    vh.locallyDriven = true;
                    if (!sameHandle) {
                        vh.colorsApplied = true;
                        vh.lastColors[0] = op.vehState.colorPrimary;
                        vh.lastColors[1] = op.vehState.colorSecondary;
                        vh.lastColors[2] = op.vehState.colorExtra1;
                        vh.lastColors[3] = op.vehState.colorExtra2;
                    }
                    vh.targetState = op.vehState;
                    if (op.handle) {
                        localCarToNetId_[op.handle] = op.vehState.entityId;
                    }
                    break;
                }
                case NetOp::Kind::SetAuthority: {
                    auto it = vehicles_.find(op.entityId);
                    if (it != vehicles_.end()) it->second.localAuthority = op.flag;
                    break;
                }
                case NetOp::Kind::RemoteShot: {
                    if (pendingShots_.size() < 128) {
                        pendingShots_.push_back({op.playerId, op.stampMs, op.vec0, op.vec1, op.uArg});
                    }
                    break;
                }
                case NetOp::Kind::IncomingImpact: {
                    if (incomingImpacts_.size() < 32) {
                        incomingImpacts_.push_back({op.playerId, op.hitKind, op.uArg, op.fArg, op.vec0, op.stampMs});
                    }
                    break;
                }
                case NetOp::Kind::SetWeather:
                    pendingWeather_ = op.iArg0;
                    break;
                case NetOp::Kind::SetTime:
                    pendingHour_ = op.iArg0;
                    pendingMinute_ = op.iArg1;
                    break;
                case NetOp::Kind::RemoteExplosion: {
                    if (auto fnExp = ResolveNative(HASH_ADD_EXPLOSION)) {
                        InvokeNativeVoid(fnExp, op.vec0.x, op.vec0.y, op.vec0.z, op.uArg, op.fArg,
                                         uint32_t(1), uint32_t(0), 1.0f);
                    }
                    break;
                }
                case NetOp::Kind::RemoteVehDamage: {
                    auto vit = vehicles_.find(op.entityId);
                    if (vit != vehicles_.end() && vit->second.nativeHandle && !vit->second.locallyDriven) {
                        if (auto fnDmgCar = ResolveNative(HASH_DAMAGE_CAR)) {
                            float force = std::clamp(op.fArg * 12.0f, 150.0f, 2500.0f);
                            InvokeNativeVoid(fnDmgCar, vit->second.nativeHandle, op.vec0.x, op.vec0.y, op.vec0.z,
                                             force, 0.25f, uint32_t(1));
                        }
                    }
                    break;
                }
                case NetOp::Kind::LocalSpawn:
                    pendingSpawnPos_ = op.vec0;
                    pendingSpawnHealth_ = op.fArg;
                    pendingLocalSpawn_ = true;
                    break;
            }
        }
    }
    g_syncPhase = "enter";

    auto fnDoesCharExist = ResolveNative(HASH_DOES_CHAR_EXIST);
    auto fnDoesVehExist = ResolveNative(HASH_DOES_VEHICLE_EXIST);
    auto fnSetCharMission = ResolveNative(HASH_SET_CHAR_AS_MISSION);
    auto fnSetCarMission = ResolveNative(HASH_SET_CAR_AS_MISSION);
    auto fnMarkCarNoNeed = ResolveNative(HASH_MARK_CAR_NO_LONGER_NEED);
    auto fnBlockHeadIk = ResolveNative(HASH_BLOCK_CHAR_HEAD_IK);

    auto charExists = [&](uint32_t h) -> bool {
        if (!h) return false;
        return fnDoesCharExist ? (InvokeNativeRet<int>(fnDoesCharExist, 0, h) != 0) : true;
    };
    auto vehExists = [&](uint32_t h) -> bool {
        if (!h) return false;
        return fnDoesVehExist ? (InvokeNativeRet<int>(fnDoesVehExist, 0, h) != 0) : true;
    };

    if (pendingLocalSpawn_) {
        g_syncPhase = "localSpawn";
        auto fnGetPlayerChar = ResolveNative(HASH_GET_PLAYER_CHAR);
        auto fnSetCoords = ResolveNative(HASH_SET_CHAR_COORDINATES);
        auto fnSetHealth = ResolveNative(HASH_SET_CHAR_HEALTH);
        uint32_t ped = 0;
        if (fnGetPlayerChar && fnSetCoords) {
            InvokeNativeVoid(fnGetPlayerChar, uint32_t(0), reinterpret_cast<uint32_t>(&ped));
            if (charExists(ped)) {
                InvokeNativeVoid(fnSetCoords, ped, pendingSpawnPos_.x, pendingSpawnPos_.y, pendingSpawnPos_.z);
                if (fnSetHealth) InvokeNativeVoid(fnSetHealth, ped, static_cast<int>(pendingSpawnHealth_));
            }
        }
        pendingLocalSpawn_ = false;
    }
    {
        uint64_t nowMs = UdpSocket::NowMs();
        if (pendingWeather_ >= 0) {
            syncedWeather_ = pendingWeather_;
            pendingWeather_ = -1;
            nextWorldLockMs_ = 0;
        }
        if (pendingHour_ >= 0 && pendingMinute_ >= 0) {
            syncedHour_ = pendingHour_;
            syncedMinute_ = pendingMinute_;
            syncedTimeAnchorMs_ = nowMs;
            pendingHour_ = pendingMinute_ = -1;
            nextWorldLockMs_ = 0;
        }
        if (syncedHour_ >= 0 && syncedMinute_ >= 0 && syncedTimeAnchorMs_ > 0 && nowMs - syncedTimeAnchorMs_ >= 2000) {
            uint64_t mins = (nowMs - syncedTimeAnchorMs_) / 2000;
            syncedTimeAnchorMs_ += mins * 2000;
            uint64_t totalMin = static_cast<uint64_t>(syncedHour_) * 60 + static_cast<uint64_t>(syncedMinute_) + mins;
            syncedHour_ = static_cast<int>((totalMin / 60) % 24);
            syncedMinute_ = static_cast<int>(totalMin % 60);
        }
        if (nowMs >= nextWorldLockMs_ && (syncedWeather_ >= 0 || (syncedHour_ >= 0 && syncedMinute_ >= 0))) {
            nextWorldLockMs_ = nowMs + 2000;
            if (syncedWeather_ >= 0) {
                g_syncPhase = "weather";
                int weather = -1;
                InvokeNativeVoid(ResolveNative(0x27E421EA), &weather);
                if (weather != syncedWeather_) {
                    InvokeNativeVoid(ResolveNative(HASH_FORCE_WEATHER_NOW), static_cast<uint32_t>(syncedWeather_));
                }
            }
            if (syncedHour_ >= 0 && syncedMinute_ >= 0) {
                g_syncPhase = "time";
                int hour = -1, minute = -1;
                InvokeNativeVoid(ResolveNative(0x384B3876), &hour, &minute);
                if (hour != syncedHour_ || minute != syncedMinute_) {
                    InvokeNativeVoid(ResolveNative(HASH_SET_TIME_OF_DAY), static_cast<uint32_t>(syncedHour_), static_cast<uint32_t>(syncedMinute_));
                }
            }
        }
        // Keep single-player unsynced random traffic/peds off so shared-world synced entities are authoritative.
        if (!preloadStandby_.load() && nowMs >= nextDensitySuppressMs_) {
            nextDensitySuppressMs_ = nowMs + 500;
            if (auto fn = ResolveNative(HASH_SET_CAR_DENSITY_MULT)) InvokeNativeVoid(fn, 0.0f);
            if (auto fn = ResolveNative(HASH_SET_RAND_CAR_DENSITY)) InvokeNativeVoid(fn, 0.0f);
            if (auto fn = ResolveNative(HASH_SET_PARKED_CAR_DENSITY)) InvokeNativeVoid(fn, 0.0f);
            if (auto fn = ResolveNative(HASH_SET_PED_DENSITY_MULT)) InvokeNativeVoid(fn, 0.0f);
            if (auto fn = ResolveNative(HASH_SET_SCEN_PED_DENSITY)) InvokeNativeVoid(fn, 0.0f, 0.0f);
            if (auto fn = ResolveNative(HASH_SWITCH_AMBIENT_PLANES)) InvokeNativeVoid(fn, uint32_t(0));
        }
    }

    {
        g_syncPhase = "readLocal";
        auto fnGetPlayerChar = ResolveNative(HASH_GET_PLAYER_CHAR);
        auto fnGetCoords = ResolveNative(HASH_GET_CHAR_COORDINATES);
        auto fnGetHeading = ResolveNative(HASH_GET_CHAR_HEADING);
        auto fnGetHealth = ResolveNative(HASH_GET_CHAR_HEALTH);
        auto fnGetVel = ResolveNative(HASH_GET_CHAR_VELOCITY);
        auto fnGetArmour = ResolveNative(HASH_GET_CHAR_ARMOUR);
        auto fnInAir = ResolveNative(HASH_IS_CHAR_IN_AIR);
        auto fnDucking = ResolveNative(HASH_IS_CHAR_DUCKING);
        auto fnSwimming = ResolveNative(HASH_IS_CHAR_SWIMMING);
        auto fnInWater = ResolveNative(HASH_IS_CHAR_IN_WATER);
        auto fnIsDead = ResolveNative(HASH_IS_CHAR_DEAD);
        auto fnIsShooting = ResolveNative(HASH_IS_CHAR_SHOOTING);
        auto fnGettingInCar = ResolveNative(HASH_IS_CHAR_GETTING_IN_CAR);
        auto fnGetWeapon = ResolveNative(HASH_GET_CURRENT_WEAPON);
        auto fnGetAmmo = ResolveNative(HASH_GET_AMMO_IN_CHAR_WEAPON);
        auto fnDefVar = ResolveNative(HASH_SET_CHAR_VARIATION_DEF);
        auto fnInAnyCar = ResolveNative(HASH_IS_CHAR_IN_ANY_CAR);
        auto fnGetCarUsing = ResolveNative(HASH_GET_CAR_CHAR_IS_USING);
        auto fnGetDriver = ResolveNative(HASH_GET_DRIVER_OF_CAR);
        auto fnGetCarModel = ResolveNative(HASH_GET_CAR_MODEL);

        uint32_t ped = 0;
        if (fnGetPlayerChar && fnGetCoords) {
            InvokeNativeVoid(fnGetPlayerChar, uint32_t(0), reinterpret_cast<uint32_t>(&ped));
            uint64_t nowModelMs = UdpSocket::NowMs();
            if (!preloadStandby_.load() && charExists(ped) && !localModelApplied_ &&
                nowModelMs >= nextLocalModelTryMs_ && localModelAttempts_ < 8) {
                auto fnIsCharModel = ResolveNative(HASH_IS_CHAR_MODEL);
                auto fnChangeModel = ResolveNative(HASH_CHANGE_PLAYER_MODEL);
                bool inCarQuick = (fnInAnyCar && InvokeNativeRet<int>(fnInAnyCar, 0, ped) != 0);
                bool isNiko = !fnIsCharModel || (InvokeNativeRet<int>(fnIsCharModel, 0, ped, HASH_MODEL_PLAYER_SP) != 0);
                bool alreadyMp = fnIsCharModel && (InvokeNativeRet<int>(fnIsCharModel, 0, ped, DEFAULT_MP_PED_MODEL) != 0);
                if (!isNiko || alreadyMp) {
                    if (fnDefVar) InvokeNativeVoid(fnDefVar, ped);
                    localModelApplied_ = true;
                    AdapterLog("[Adapter] Local player ped ready with multiplayer model");
                } else if (!inCarQuick && fnChangeModel) {
                    if (RequestAndCheckModel(DEFAULT_MP_PED_MODEL)) {
                        nextLocalModelTryMs_ = nowModelMs + 500;
                        ++localModelAttempts_;
                        int savedHp = 100;
                        uint32_t savedArm = 0, savedWep = 0, savedAmmo = 0;
                        if (fnGetHealth) InvokeNativeVoid(fnGetHealth, ped, reinterpret_cast<uint32_t>(&savedHp));
                        if (fnGetArmour) InvokeNativeVoid(fnGetArmour, ped, reinterpret_cast<uint32_t>(&savedArm));
                        if (fnGetWeapon) InvokeNativeVoid(fnGetWeapon, ped, reinterpret_cast<uint32_t>(&savedWep));
                        if (fnGetAmmo && savedWep != 0) InvokeNativeVoid(fnGetAmmo, ped, savedWep, reinterpret_cast<uint32_t>(&savedAmmo));
                        if (auto fnClr = ResolveNative(HASH_CLEAR_CHAR_TASKS)) InvokeNativeVoid(fnClr, ped);

                        bool callOk = InvokeNativeVoid(fnChangeModel, uint32_t(0), DEFAULT_MP_PED_MODEL);
                        uint32_t newPed = 0;
                        InvokeNativeVoid(fnGetPlayerChar, uint32_t(0), reinterpret_cast<uint32_t>(&newPed));
                        if (charExists(newPed)) ped = newPed;

                        bool switched = callOk && (!fnIsCharModel || InvokeNativeRet<int>(fnIsCharModel, 0, ped, HASH_MODEL_PLAYER_SP) == 0);
                        if (switched) {
                            if (fnDefVar) InvokeNativeVoid(fnDefVar, ped);
                            if (auto fnSetHp = ResolveNative(HASH_SET_CHAR_HEALTH)) {
                                InvokeNativeVoid(fnSetHp, ped, std::max(savedHp, 100));
                            }
                            if (savedArm > 0) {
                                if (auto fnAddArm = ResolveNative(HASH_ADD_ARMOUR_TO_CHAR)) {
                                    InvokeNativeVoid(fnAddArm, ped, savedArm);
                                }
                            }
                            if (savedWep != 0) {
                                if (auto fnGive = ResolveNative(HASH_GIVE_WEAPON_TO_CHAR)) {
                                    InvokeNativeVoid(fnGive, ped, savedWep, savedAmmo, uint32_t(1));
                                }
                                if (auto fnSetW = ResolveNative(HASH_SET_CURRENT_WEAPON)) {
                                    InvokeNativeVoid(fnSetW, ped, savedWep, uint32_t(1));
                                }
                            }
                            if (auto fnMarkNo = ResolveNative(HASH_MARK_MODEL_NO_LONG)) {
                                InvokeNativeVoid(fnMarkNo, DEFAULT_MP_PED_MODEL);
                            }
                            localModelApplied_ = true;
                            AdapterLog("[Adapter] Switched local player ped from Niko to M_Y_MULTIPLAYER (0x879495E2)");
                        } else {
                            AdapterLog("[Adapter] CHANGE_PLAYER_MODEL pending/retry attempt=" + std::to_string(localModelAttempts_));
                        }
                    }
                }
            }
            if (charExists(ped)) {
                uint64_t nowMs = UdpSocket::NowMs();
                float x = 0, y = 0, z = 0, h = 0;
                int hp = 100;
                uint32_t armour = 0, weapon = 0, ammo = 0;
                InvokeNativeVoid(fnGetCoords, ped, reinterpret_cast<uint32_t>(&x), reinterpret_cast<uint32_t>(&y), reinterpret_cast<uint32_t>(&z));
                if (fnGetHeading) InvokeNativeVoid(fnGetHeading, ped, reinterpret_cast<uint32_t>(&h));
                if (fnGetHealth) InvokeNativeVoid(fnGetHealth, ped, reinterpret_cast<uint32_t>(&hp));
                if (fnGetArmour) InvokeNativeVoid(fnGetArmour, ped, reinterpret_cast<uint32_t>(&armour));
                if (fnGetWeapon) InvokeNativeVoid(fnGetWeapon, ped, reinterpret_cast<uint32_t>(&weapon));
                if (fnGetAmmo && weapon != 0) InvokeNativeVoid(fnGetAmmo, ped, weapon, reinterpret_cast<uint32_t>(&ammo));

                // GTA V-style 0-ammo weapon persistence + dry-fire aim & metallic click
                auto isFirearm = [](uint32_t w) -> bool {
                    return (w >= 7 && w <= 18) || (w >= 26 && w <= 45);
                };
                bool localDeadNow = (hp <= 0) || (fnIsDead && InvokeNativeRet<int>(fnIsDead, 0, ped) != 0);
                if (localDeadNow) {
                    if (auto fnTimeScale = ResolveNative(HASH_SET_TIME_SCALE)) {
                        InvokeNativeVoid(fnTimeScale, 1.0f);
                    }
                    if (version_ == GameVersion::IV_1070 && baseAddr_) {
                        auto* ts1 = reinterpret_cast<float*>(baseAddr_ + 0xB1D9D8);
                        auto* ts2 = reinterpret_cast<float*>(baseAddr_ + 0xB1D9DC);
                        auto* ts3 = reinterpret_cast<float*>(baseAddr_ + 0xB1D9E0);
                        if (*ts1 < 0.99f) *ts1 = 1.0f;
                        if (*ts2 < 0.99f) *ts2 = 1.0f;
                        if (*ts3 < 0.99f) *ts3 = 1.0f;
                    }
                }
                bool localInCarNow = (fnInAnyCar && InvokeNativeRet<int>(fnInAnyCar, 0, ped) != 0);
                auto fnForcedAim = ResolveNative(HASH_SET_PLAYER_FORCED_AIM);

                bool emptyFirearmHeld = !localDeadNow && !localInCarNow && isFirearm(weapon) && (ammo == 0);
                if (emptyFirearmHeld) {
                    uint32_t curClip = 0;
                    if (auto fnGetClip = ResolveNative(0x612C748F)) {
                        InvokeNativeVoid(fnGetClip, ped, weapon, reinterpret_cast<uint32_t>(&curClip));
                    }
                    if (curClip > 0) {
                        if (auto fnSetClip = ResolveNative(HASH_SET_AMMO_IN_CLIP)) {
                            InvokeNativeVoid(fnSetClip, ped, weapon, uint32_t(0));
                        }
                    }
                    HWND fgNow = GetForegroundWindow();
                    HWND gameRootNow = g_gameHwnd ? GetAncestor(g_gameHwnd, GA_ROOT) : nullptr;
                    bool fgInput = g_gameHwnd && (fgNow == g_gameHwnd || (gameRootNow && fgNow == gameRootNow)) &&
                                   !IsInputCaptured() && !nuiMouseActive_ && !scriptMenuActive_ && !menuOpen_;
                    bool rmb = fgInput && ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
                    bool lmb = fgInput && ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
                    if (rmb || lmb) {
                        if (fnForcedAim && !dryAimForced_) {
                            InvokeNativeVoid(fnForcedAim, uint32_t(0), uint32_t(1));
                            dryAimForced_ = true;
                        }
                        if (lmb && !prevDryLmb_) {
                            static const std::vector<uint8_t> kDryFireWav = []() {
                                constexpr uint32_t sampleRate = 44100;
                                constexpr uint32_t numSamples = 2100; // ~47.6ms crisp mechanical firing-pin click
                                constexpr uint32_t dataBytes = numSamples * 2;
                                std::vector<uint8_t> wav(44 + dataBytes, 0);
                                auto writeU32 = [&](size_t off, uint32_t v) {
                                    std::memcpy(wav.data() + off, &v, 4);
                                };
                                auto writeU16 = [&](size_t off, uint16_t v) {
                                    std::memcpy(wav.data() + off, &v, 2);
                                };
                                std::memcpy(wav.data() + 0, "RIFF", 4);
                                writeU32(4, 36 + dataBytes);
                                std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
                                writeU32(16, 16);
                                writeU16(20, 1);
                                writeU16(22, 1);
                                writeU32(24, sampleRate);
                                writeU32(28, sampleRate * 2);
                                writeU16(32, 2);
                                writeU16(34, 16);
                                std::memcpy(wav.data() + 36, "data", 4);
                                writeU32(40, dataBytes);
                                uint32_t rng = 0x9E3779B9u;
                                for (uint32_t i = 0; i < numSamples; ++i) {
                                    double t = static_cast<double>(i) / sampleRate;
                                    rng = rng * 1664525u + 1013904223u;
                                    double noise = (static_cast<int32_t>(rng) / 2147483648.0);
                                    // Layer 1: crisp sear snap + steel chamber resonance (t=0)
                                    double env1 = std::exp(-t * 240.0) * std::min(1.0, t / 0.0004);
                                    double body = std::sin(2.0 * 3.14159265 * 2950.0 * t) * 0.55 +
                                                  std::sin(2.0 * 3.14159265 * 4800.0 * t) * 0.35 +
                                                  std::sin(2.0 * 3.14159265 * 1320.0 * t) * 0.25 +
                                                  noise * 0.35;
                                    // Layer 2: subtle spring/trigger reset micro-click at 16ms
                                    double s2 = 0.0;
                                    if (t >= 0.016) {
                                        double t2 = t - 0.016;
                                        double env2 = std::exp(-t2 * 360.0) * std::min(1.0, t2 / 0.0004);
                                        s2 = (std::sin(2.0 * 3.14159265 * 3600.0 * t2) * 0.65 + noise * 0.35) * env2 * 0.35;
                                    }
                                    double sample = std::clamp((body * env1 + s2) * 0.72, -0.95, 0.95);
                                    int16_t pcm = static_cast<int16_t>(sample * 32767.0);
                                    std::memcpy(wav.data() + 44 + i * 2, &pcm, 2);
                                }
                                return wav;
                            }();
                            PlaySoundA(reinterpret_cast<LPCSTR>(kDryFireWav.data()), nullptr,
                                       SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
                            AdapterLog("[Weapon] Dry-fire click (weapon=" + std::to_string(weapon) + ")");
                        }
                    } else if (dryAimForced_) {
                        if (fnForcedAim) InvokeNativeVoid(fnForcedAim, uint32_t(0), uint32_t(0));
                        dryAimForced_ = false;
                    }
                    prevDryLmb_ = lmb;
                } else {
                    if (dryAimForced_) {
                        if (fnForcedAim) InvokeNativeVoid(fnForcedAim, uint32_t(0), uint32_t(0));
                        dryAimForced_ = false;
                    }
                    prevDryLmb_ = false;
                }

                PlayerStateSnapshot snap{};
                Vec3 newPos{x, y, z};
                bool gotNativeVel = false;
                if (fnGetVel) {
                    float vx = 0, vy = 0, vz = 0;
                    InvokeNativeVoid(fnGetVel, ped, reinterpret_cast<uint32_t>(&vx), reinterpret_cast<uint32_t>(&vy), reinterpret_cast<uint32_t>(&vz));
                    if (std::isfinite(vx) && std::isfinite(vy) && std::isfinite(vz)) {
                        snap.velocity = {vx, vy, vz};
                        gotNativeVel = true;
                    }
                }
                if (!gotNativeVel && hasCachedLocalState_ && lastLocalSampleMs_ > 0 && nowMs > lastLocalSampleMs_) {
                    float dt = static_cast<float>(nowMs - lastLocalSampleMs_) * 0.001f;
                    if (dt > 0.005f && dt < 0.5f) {
                        snap.velocity = (newPos - cachedLocalState_.position) * (1.0f / dt);
                    }
                }
                if (hasCachedLocalState_ && nowMs > lastLocalSampleMs_)
                    snap.velocity = CheckedVelocity(snap.velocity, newPos - cachedLocalState_.position,
                        float(nowMs-lastLocalSampleMs_)*.001f, 85.f);
                lastLocalSampleMs_ = nowMs;
                snap.position = newPos;
                snap.heading = h;
                if (hasCachedLocalState_ && hp < lastObservedLocalHp_ - 1 && (nowMs - lastLocalContactMs_ > 150)) {
                    lastLocalHpDropMs_ = nowMs;
                }
                lastObservedLocalHp_ = hp;
                snap.health = static_cast<float>(hp);
                snap.armor = static_cast<float>(armour);
                uint32_t localModel = 0;
                if (auto fnGetModel = ResolveNative(HASH_GET_CHAR_MODEL)) {
                    InvokeNativeVoid(fnGetModel, ped, reinterpret_cast<uint32_t>(&localModel));
                }
                snap.modelHash = (localModel && localModel != HASH_MODEL_PLAYER_SP) ? localModel : DEFAULT_MP_PED_MODEL;
                snap.weaponHash = weapon;
                uint32_t clipAmmo = 0;
                if (weapon && InvokeNativeRet<int>(ResolveNative(0x612C748F),0,ped,weapon,&clipAmmo)
                    && clipAmmo<=ammo && clipAmmo<65535) snap.clipAmmo=uint16_t(clipAmmo);
                snap.weaponAmmo = ammo;
                snap.timestampMs = static_cast<uint32_t>(nowMs);

                // Sync clothing/props & reload/climbing/drive-by states cleanly
                if (nowMs >= nextAppearanceScanMs_) {
                    nextAppearanceScanMs_ = nowMs + 500;
                    ReadPedAppearance(*this, ped, cachedLocalAppearance_);
                }
                if (cachedLocalAppearance_.hash != 0) {
                    snap.appearance = cachedLocalAppearance_;
                    snap.extraFlags |= PEF_APPEARANCE;
                }
                if (weapon == prevReloadWeapon_ && weapon > 3 && prevLocalClipAmmo_ != 0xffff &&
                    snap.clipAmmo != 0xffff && snap.clipAmmo > prevLocalClipAmmo_) {
                    localReloadUntilMs_ = nowMs + 1100;
                } else if (weapon > 3 && (GetAsyncKeyState('R') & 0x8000) != 0 && snap.clipAmmo != 0xffff &&
                           ammo > snap.clipAmmo && !IsInputCaptured() && !nuiMouseActive_ && !scriptMenuActive_) {
                    localReloadUntilMs_ = nowMs + 1100;
                }
                prevReloadWeapon_ = weapon;
                prevLocalClipAmmo_ = snap.clipAmmo;
                if (nowMs < localReloadUntilMs_ && !localDeadNow && weapon > 3) {
                    snap.moveFlags |= PMF_RELOADING;
                }
                if (auto fnClimb = ResolveNative(HASH_IS_PED_CLIMBING)) {
                    if (InvokeNativeRet<int>(fnClimb, 0, ped) != 0) {
                        snap.extraFlags |= PEF_CLIMBING;
                    }
                }
                if (auto fnCov = ResolveNative(HASH_IS_PED_IN_COVER)) {
                    if (InvokeNativeRet<int>(fnCov, 0, ped) != 0) {
                        snap.extraFlags |= PEF_COVER;
                    }
                }
                if (auto fnVis = ResolveNative(HASH_IS_CHAR_VISIBLE)) {
                    if (InvokeNativeRet<int>(fnVis, 1, ped) == 0) {
                        snap.extraFlags |= PEF_INVISIBLE;
                    }
                }
                if (nowMs >= nextExplosionScanMs_) {
                    nextExplosionScanMs_ = nowMs + 120;
                    if (auto fnExpSphere = ResolveNative(HASH_IS_EXPLOSION_IN_SPHERE)) {
                        for (uint32_t et = 0; et <= 7; ++et) {
                            if (InvokeNativeRet<int>(fnExpSphere, 0, et, x, y, z, 32.0f) != 0) {
                                if (nowMs - lastExplosionEmitMs_ > 450) {
                                    lastExplosionEmitMs_ = nowMs;
                                    lastExplosionPos_ = newPos;
                                    localExplosions_.push_back({newPos, et, 1.0f});
                                    if (localExplosions_.size() > 8) localExplosions_.pop_front();
                                }
                                break;
                            }
                        }
                    }
                }

                if (hp <= 0 || (fnIsDead && InvokeNativeRet<int>(fnIsDead, 0, ped) != 0)) {
                    snap.moveFlags |= PMF_DEAD;
                }
                const bool localInAir = (fnInAir && InvokeNativeRet<int>(fnInAir, 0, ped) != 0);
                if (localInAir) {
                    if (!prevLocalInAir_) {
                        localJumpDescending_ = (snap.velocity.z < -0.25f);
                    } else if (snap.velocity.z < -0.25f) {
                        localJumpDescending_ = true;
                    }
                    snap.moveFlags |= localJumpDescending_ ? PMF_FALLING : PMF_JUMPING;
                    localJumpPressedUntilMs_ = 0;
                    localJumpCooldownUntilMs_ = nowMs + 750;
                    prevLocalInAir_ = true;
                } else {
                    if (prevLocalInAir_) {
                        localGroundedAtMs_ = nowMs;
                        localJumpDescending_ = false;
                        if (localJumpCooldownUntilMs_ < nowMs + 280) {
                            localJumpCooldownUntilMs_ = nowMs + 280;
                        }
                    }
                    prevLocalInAir_ = false;
                }
                if (fnDucking && InvokeNativeRet<int>(fnDucking, 0, ped) != 0) {
                    snap.moveFlags |= PMF_CROUCHING;
                }
                if ((fnSwimming && InvokeNativeRet<int>(fnSwimming, 0, ped) != 0) ||
                    (fnInWater && InvokeNativeRet<int>(fnInWater, 0, ped) != 0)) {
                    snap.moveFlags |= PMF_SWIMMING;
                }
                if (fnGettingInCar && InvokeNativeRet<int>(fnGettingInCar, 0, ped) != 0) {
                    snap.moveFlags |= PMF_ENTERING_VEH;
                }
                if (fnIsShooting && InvokeNativeRet<int>(fnIsShooting, 0, ped) != 0) {
                    snap.moveFlags |= PMF_FIRING;
                }
                if (InvokeNativeRet<int>(ResolveNative(0x3E251ADE), 0, ped)) snap.moveFlags |= PMF_RAGDOLL;
                HWND fgCap = GetForegroundWindow();
                HWND rootCap = g_gameHwnd ? GetAncestor(g_gameHwnd, GA_ROOT) : nullptr;
                bool capFgInput = g_gameHwnd && (fgCap == g_gameHwnd || (rootCap && fgCap == rootCap)) &&
                                  !IsInputCaptured() && !nuiMouseActive_ && !scriptMenuActive_ && !menuOpen_;
                if (!localInCarNow && !localDeadNow && !(snap.moveFlags & (PMF_RAGDOLL | PMF_SWIMMING))) {
                    auto controlPressed = ResolveNative(0x0E635761);
                    auto pressed = [&](uint32_t control) {
                        return InvokeNativeRet<int>(controlPressed, 0, uint32_t(0), control) != 0;
                    };
                    bool spaceDown = capFgInput && ((controlPressed && pressed(2)) || (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0);
                    if (spaceDown && !prevSpaceKey_ && !localInAir &&
                        (nowMs - localGroundedAtMs_ >= 240) && nowMs >= localJumpCooldownUntilMs_) {
                        localJumpPressedUntilMs_ = nowMs + 220;
                        localJumpCooldownUntilMs_ = nowMs + 800;
                        localJumpDescending_ = false;
                    }
                    prevSpaceKey_ = spaceDown;
                    if (nowMs < localJumpPressedUntilMs_ && !localInAir && !localJumpDescending_) {
                        snap.moveFlags |= PMF_JUMPING;
                    }
                    // GTA IV pad controls: attack, melee attacks 1-3 and kick.
                    bool lmbDown = capFgInput && weapon <= 3 && (controlPressed
                        ? pressed(4) || pressed(59) || pressed(60) || pressed(61) || pressed(62)
                        : (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
                    if (weapon <= 3 && lmbDown && !prevMeleeLmb_) {
                        localMeleeEdgeUntilMs_ = nowMs + 140;
                    }
                    prevMeleeLmb_ = lmbDown;
                    if (weapon <= 3 && nowMs < localMeleeEdgeUntilMs_) {
                        snap.moveFlags |= PMF_MELEE;
                    }
                } else {
                    prevSpaceKey_ = false;
                    prevMeleeLmb_ = false;
                }
                auto playing = ResolveNative(0x673E4CD2);
                auto captureClip = [&](const ScriptClip& c) {
                    if (!InvokeNativeRet<int>(playing,0,ped,c.group,c.name)) return false;
                    float phase = 0;
                    InvokeNativeVoid(ResolveNative(0x555D3B8C),ped,c.group,c.name,&phase);
                    snap.animGroupHash = c.groupKey;
                    snap.animNameHash = c.nameKey;
                    if (std::isfinite(phase)) snap.animPhase = uint16_t(std::clamp(phase,0.f,1.f)*65535);
                    return true;
                };
                if (weapon <= 3 && !(snap.moveFlags & (PMF_RAGDOLL | PMF_DEAD | PMF_SWIMMING))) {
                    auto group = weapon == 0 ? ClipKey("melee_player_unarmed") :
                        weapon == 3 ? ClipKey("melee_knife_core") : ClipKey("melee_baseball_core");
                    for (const auto& c : strikes) {
                        if (c.groupKey == group && captureClip(c)) {
                            snap.moveFlags |= PMF_MELEE;
                            break;
                        }
                    }
                }
                // A standing jump starts with a planted-feet animation before IS_CHAR_IN_AIR.
                if (!localInAir && !localJumpDescending_ && (nowMs - localGroundedAtMs_ >= 280) &&
                    !(snap.moveFlags & (PMF_RAGDOLL | PMF_DEAD | PMF_SWIMMING | PMF_FALLING))) {
                    const char* jgrp = weapon >= 10 ? "jump_rifle" : "jump_std";
                    if (InvokeNativeRet<int>(playing, 0, ped, jgrp, "jump_on_spot") ||
                        InvokeNativeRet<int>(playing, 0, ped, jgrp, "jump_takeoff_l") ||
                        InvokeNativeRet<int>(playing, 0, ped, jgrp, "jump_takeoff_r")) {
                        snap.moveFlags |= PMF_JUMPING;
                    }
                }
                if (!snap.animNameHash && !scriptAnim_.empty()) {
                    ScriptClip task{scriptGroup_.c_str(), scriptAnim_.c_str(), scriptBlendIn_ > 0.1f ? scriptBlendIn_ : 8.0f};
                    if (captureClip(task) && !FindClip(snap)) {
                        snap.scriptGroup = scriptGroup_;
                        snap.scriptAnim = scriptAnim_;
                        snap.animFlags = scriptAnimFlags_;
                        snap.animBlendIn = scriptBlendIn_;
                        snap.animSpeed = scriptSpeed_;
                        snap.animStartPhase = scriptStartPhase_;
                    } else if (!InvokeNativeRet<int>(playing, 0, ped, scriptGroup_.c_str(), scriptAnim_.c_str())) {
                        scriptGroup_.clear();
                        scriptAnim_.clear();
                        scriptAnimFlags_ = PAF_NONE;
                        scriptBlendIn_ = 8.0f;
                        scriptSpeed_ = 1.0f;
                        scriptStartPhase_ = 0.0f;
                    }
                }
                if (!snap.animNameHash && cachedLocalState_.animNameHash) {
                    if (auto previous = FindClip(cachedLocalState_); previous && !IsStrike(cachedLocalState_))
                        captureClip(*previous);
                }
                if (!snap.animNameHash && nowMs >= nextAmbientClipScanMs_) {
                    nextAmbientClipScanMs_ = nowMs + 40;
                    for (const auto& c : clips) if (captureClip(c)) break;
                }
                uint16_t gait = Gait(std::hypot(snap.velocity.x, snap.velocity.y), cachedLocalState_.moveFlags);
                if (capFgInput && !localInCarNow && std::hypot(snap.velocity.x, snap.velocity.y) > 1.05f &&
                    (((GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0) || ((GetAsyncKeyState(VK_RSHIFT) & 0x8000) != 0))) {
                    gait = std::hypot(snap.velocity.x, snap.velocity.y) > 3.6f ? PMF_SPRINTING : PMF_RUNNING;
                }
                snap.moveFlags |= gait;

                constexpr float radians = 3.14159265f / 180.f;
                float yaw = h*radians, pitch = 0.f;
                if (g_gameHwnd && GetForegroundWindow() == g_gameHwnd && !chatOpen_ && !consoleOpen_ &&
                    ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) || (emptyFirearmHeld && (GetAsyncKeyState(VK_LBUTTON) & 0x8000)))) {
                    snap.moveFlags |= PMF_AIMING;
                }
                if (snap.moveFlags & (PMF_FIRING | PMF_AIMING)) {
                    if (localInCarNow) snap.extraFlags |= PEF_DRIVEBY;
                    uint32_t cam = 0;
                    InvokeNativeVoid(ResolveNative(0x0B2A2801), &cam);
                    float cx = 0, cy = 0, cz = 0;
                    if (cam && InvokeNativeVoid(ResolveNative(0x51A06698), cam, &cx, &cy, &cz)
                        && std::isfinite(cx) && std::isfinite(cz)) {
                        pitch = cx*radians;
                        yaw = cz*radians;
                    }
                }
                Vec3 fwd{-std::sin(yaw)*std::cos(pitch), std::cos(yaw)*std::cos(pitch), std::sin(pitch)};
                Vec3 origin{x,y,z+.55f};
                snap.aimTarget = origin + fwd*100.f;
                if (Fired(snap,cachedLocalState_) && nowMs-lastLocalShotMs_ >= 30) {
                    lastLocalShotMs_ = nowMs;
                    if (localShots_.size() == 16) localShots_.pop_front();
                    localShots_.push_back({0, nowMs, origin + fwd*.6f, snap.aimTarget, weapon});
                }

                // Track vehicle occupancy & register street cars automatically
                g_syncPhase = "readLocalVehicle";
                for (auto& [vid, vh] : vehicles_) vh.locallyDriven = false;
                hasCachedLocalVehState_ = false;
                auto isRemoteDrivenCar = [&](uint32_t netVid, uint32_t carH) -> bool {
                    if (netVid != INVALID_ENTITY_ID) {
                        for (const auto& [rpid, rp] : remotePeds_) {
                            if (!rp.pendingDelete && rp.targetState.vehicleId == netVid && rp.targetState.seatIndex == 0) {
                                return true;
                            }
                        }
                    }
                    uint32_t drv = 0;
                    if (fnGetDriver) InvokeNativeVoid(fnGetDriver, carH, reinterpret_cast<uint32_t>(&drv));
                    if (drv && drv != ped) {
                        for (const auto& [rpid, rp] : remotePeds_) {
                            if (rp.nativeHandle == drv) return true;
                        }
                    }
                    return false;
                };
                auto findFreePassSeat = [&](uint32_t carH, uint32_t netVid) -> int8_t {
                    auto fnGetMaxPass = ResolveNative(HASH_GET_MAX_PASSENGERS);
                    auto fnSeatFree = ResolveNative(HASH_IS_PASSENGER_SEAT_FREE);
                    uint32_t seats = 3;
                    if (fnGetMaxPass) InvokeNativeVoid(fnGetMaxPass, carH, &seats);
                    seats = std::min(seats, 15u);
                    for (uint32_t s = 0; s < seats; ++s) {
                        if (fnSeatFree && InvokeNativeRet<int>(fnSeatFree, 0, carH, s) == 0) continue;
                        bool takenByRemote = false;
                        if (netVid != INVALID_ENTITY_ID) {
                            for (const auto& [rpid, rp] : remotePeds_) {
                                if (!rp.pendingDelete && rp.targetState.vehicleId == netVid &&
                                    rp.targetState.seatIndex == static_cast<int8_t>(s + 1)) {
                                    takenByRemote = true;
                                    break;
                                }
                            }
                        }
                        if (!takenByRemote) return static_cast<int8_t>(s);
                    }
                    return -1;
                };

                bool inAnyCarNow = (fnInAnyCar && fnGetCarUsing && InvokeNativeRet<int>(fnInAnyCar, 0, ped) != 0);
                if (!inAnyCarNow) {
                    HWND fg = GetForegroundWindow();
                    HWND gameRoot = g_gameHwnd ? GetAncestor(g_gameHwnd, GA_ROOT) : nullptr;
                    bool fgActive = (g_gameHwnd && (fg == g_gameHwnd || (gameRoot && fg == gameRoot)));
                    bool fDown = fgActive && !IsInputCaptured() && !nuiMouseActive_ && !scriptMenuActive_ &&
                                 ((GetAsyncKeyState('F') & 0x8000) != 0);
                    bool fEdge = fDown && !prevFKey_;
                    prevFKey_ = fDown;
                    if (fEdge) fKeyProtectUntilMs_ = nowMs + 650;

                    bool gettingInNow = (snap.moveFlags & PMF_ENTERING_VEH) != 0;
                    if (fEdge || nowMs < fKeyProtectUntilMs_ || gettingInNow) {
                        uint32_t targetCar = 0;
                        auto fnWouldEnter = ResolveNative(HASH_GET_VEH_WOULD_ENTER);
                        if (fnWouldEnter) InvokeNativeVoid(fnWouldEnter, uint32_t(0), reinterpret_cast<uint32_t>(&targetCar));
                        if (!vehExists(targetCar) && fnGetCarUsing) {
                            InvokeNativeVoid(fnGetCarUsing, ped, reinterpret_cast<uint32_t>(&targetCar));
                        }
                        if (!vehExists(targetCar) && fEdge) {
                            auto fnGetCarPos = ResolveNative(HASH_GET_CAR_COORDINATES);
                            float bestDistSq = 7.5f * 7.5f;
                            for (const auto& [vid, vh] : vehicles_) {
                                if (!vehExists(vh.nativeHandle) || !isRemoteDrivenCar(vid, vh.nativeHandle)) continue;
                                float cx = vh.targetState.position.x, cy = vh.targetState.position.y, cz = vh.targetState.position.z;
                                if (fnGetCarPos) {
                                    InvokeNativeVoid(fnGetCarPos, vh.nativeHandle, reinterpret_cast<uint32_t>(&cx),
                                                     reinterpret_cast<uint32_t>(&cy), reinterpret_cast<uint32_t>(&cz));
                                }
                                float dSq = (cx - x) * (cx - x) + (cy - y) * (cy - y) + (cz - z) * (cz - z);
                                if (dSq < bestDistSq) {
                                    bestDistSq = dSq;
                                    targetCar = vh.nativeHandle;
                                }
                            }
                        }
                        if (vehExists(targetCar)) {
                            auto nIt = localCarToNetId_.find(targetCar);
                            uint32_t netVid = (nIt != localCarToNetId_.end()) ? nIt->second : INVALID_ENTITY_ID;
                            if (isRemoteDrivenCar(netVid, targetCar)) {
                                if (pendingPassVeh_ != targetCar || nowMs >= pendingPassUntilMs_) {
                                    int8_t freeSeat = findFreePassSeat(targetCar, netVid);
                                    auto fnClrTasks = ResolveNative(HASH_CLEAR_CHAR_TASKS);
                                    auto fnTaskPass = ResolveNative(HASH_TASK_ENTER_CAR_PASS);
                                    if (fnClrTasks) InvokeNativeVoid(fnClrTasks, ped);
                                    if (freeSeat >= 0 && fnTaskPass) {
                                        InvokeNativeVoid(fnTaskPass, ped, targetCar, uint32_t(8000), static_cast<uint32_t>(freeSeat));
                                        pendingPassVeh_ = targetCar;
                                        pendingPassSeat_ = freeSeat;
                                        pendingPassUntilMs_ = nowMs + 7500;
                                        AdapterLog("[Adapter] Entering remote-driven car handle=" + std::to_string(targetCar) +
                                                   " as passenger seat=" + std::to_string(static_cast<int>(freeSeat) + 1));
                                    } else {
                                        pendingPassVeh_ = 0;
                                        pendingPassSeat_ = -1;
                                        fKeyProtectUntilMs_ = 0;
                                        if (freeSeat < 0) PushNotification("No free passenger seats");
                                    }
                                }
                            }
                        }
                    } else if (nowMs >= pendingPassUntilMs_) {
                        pendingPassVeh_ = 0;
                        pendingPassSeat_ = -1;
                    }
                } else {
                    prevFKey_ = false;
                    fKeyProtectUntilMs_ = 0;
                }

                auto requestVehicleNetSync = [&](uint32_t carHandle) {
                    if (!vehExists(carHandle)) return;
                    if (localCarToNetId_.find(carHandle) != localCarToNetId_.end()) return;
                    if (requestedCarHandles_.find(carHandle) != requestedCarHandles_.end() || hasPendingVehCreate_) return;
                    requestedCarHandles_[carHandle] = 1;
                    if (fnSetCarMission) InvokeNativeVoid(fnSetCarMission, carHandle);
                    uint32_t cModel = DEFAULT_VEHICLE_MODEL;
                    if (fnGetCarModel) InvokeNativeVoid(fnGetCarModel, carHandle, reinterpret_cast<uint32_t>(&cModel));
                    pendingVehCreate_ = VehicleStateSnapshot{};
                    pendingVehCreate_.modelHash = cModel;
                    pendingVehCreate_.position = {x, y, z};
                    pendingVehCreate_.rotation = {0.0f, 0.0f, h};
                    ReadFullVehicleSnapshot(*this, carHandle, nowMs, pendingVehCreate_);
                    pendingVehLocalHandle_ = carHandle;
                    hasPendingVehCreate_ = true;
                    char lbuf[192];
                    std::snprintf(lbuf, sizeof(lbuf),
                                  "[Adapter] Registered car handle=%u model=0x%08X colors=(%u,%u,%u,%u) for net sync",
                                  carHandle, cModel,
                                  pendingVehCreate_.colorPrimary, pendingVehCreate_.colorSecondary,
                                  pendingVehCreate_.colorExtra1, pendingVehCreate_.colorExtra2);
                    AdapterLog(lbuf);
                };

                // While getting into a vehicle, attach vehicleId + seatIndex immediately so remote clients play the entry animation in sync.
                if (!inAnyCarNow && (snap.moveFlags & PMF_ENTERING_VEH) != 0 && fnGetCarUsing) {
                    uint32_t entCar = 0;
                    InvokeNativeVoid(fnGetCarUsing, ped, reinterpret_cast<uint32_t>(&entCar));
                    if (!vehExists(entCar) && vehExists(pendingPassVeh_)) {
                        entCar = pendingPassVeh_;
                    }
                    if (!vehExists(entCar)) {
                        float bestD2 = 30.25f; // 5.5m
                        auto fnCarPos = ResolveNative(HASH_GET_CAR_COORDINATES);
                        for (const auto& [nid, vh] : vehicles_) {
                            if (vh.pendingDelete || !vehExists(vh.nativeHandle)) continue;
                            float vx = vh.targetState.position.x, vy = vh.targetState.position.y, vz = vh.targetState.position.z;
                            if (fnCarPos) InvokeNativeVoid(fnCarPos, vh.nativeHandle, &vx, &vy, &vz);
                            float d2 = (vx - x) * (vx - x) + (vy - y) * (vy - y) + (vz - z) * (vz - z);
                            if (d2 < bestD2) { bestD2 = d2; entCar = vh.nativeHandle; }
                        }
                    }
                    if (vehExists(entCar)) {
                        localEnteringVehHandle_ = entCar;
                        auto carIt = localCarToNetId_.find(entCar);
                        if (carIt == localCarToNetId_.end()) {
                            requestVehicleNetSync(entCar);
                        } else {
                            snap.vehicleId = carIt->second;
                            if (pendingPassVeh_ == entCar && pendingPassSeat_ >= 0) {
                                snap.seatIndex = static_cast<int8_t>(pendingPassSeat_ + 1);
                            } else if (isRemoteDrivenCar(carIt->second, entCar)) {
                                int8_t fs = findFreePassSeat(entCar, carIt->second);
                                snap.seatIndex = fs >= 0 ? static_cast<int8_t>(fs + 1) : 1;
                            } else {
                                snap.seatIndex = 0;
                            }
                        }
                    }
                }

                if (inAnyCarNow) {
                    localEnteringVehHandle_ = 0;
                    uint32_t carHandle = 0;
                    InvokeNativeVoid(fnGetCarUsing, ped, reinterpret_cast<uint32_t>(&carHandle));
                    if (vehExists(carHandle)) {
                        snap.moveFlags |= PMF_IN_VEHICLE;
                        uint32_t driverPed = 0;
                        if (fnGetDriver) InvokeNativeVoid(fnGetDriver, carHandle, reinterpret_cast<uint32_t>(&driverPed));
                        snap.seatIndex = driverPed == ped ? 0 : -1;
                        if (driverPed != ped) {
                            uint32_t seats = 0;
                            InvokeNativeVoid(ResolveNative(HASH_GET_MAX_PASSENGERS), carHandle, &seats);
                            for (uint32_t seat = 0; seat < std::min(seats,15u); ++seat) {
                                uint32_t occupant = 0;
                                InvokeNativeVoid(ResolveNative(HASH_GET_CHAR_PASSENGER_SEAT),carHandle,seat,&occupant);
                                if (occupant == ped) { snap.seatIndex = static_cast<int8_t>(seat+1); break; }
                            }
                        }
                        if (pendingPassVeh_ == carHandle) {
                            pendingPassVeh_ = 0;
                            pendingPassSeat_ = -1;
                        }

                        auto carIt = localCarToNetId_.find(carHandle);
                        if (carIt != localCarToNetId_.end()) {
                            // Never allow hijacking a remote driver seat if a remote player is already sitting there.
                            if (snap.seatIndex == 0 && isRemoteDrivenCar(carIt->second, carHandle)) {
                                int8_t freeSeat = findFreePassSeat(carHandle, carIt->second);
                                auto fnWarpPass = ResolveNative(HASH_WARP_INTO_PASSENGER);
                                auto fnWarpOut = ResolveNative(HASH_WARP_FROM_CAR_COORD);
                                if (freeSeat >= 0 && fnWarpPass) {
                                    InvokeNativeVoid(fnWarpPass, ped, carHandle, static_cast<uint32_t>(freeSeat));
                                    snap.seatIndex = static_cast<int8_t>(freeSeat + 1);
                                } else if (fnWarpOut) {
                                    InvokeNativeVoid(fnWarpOut, ped, x + 1.5f, y, z);
                                    snap.moveFlags &= ~PMF_IN_VEHICLE;
                                    snap.seatIndex = -1;
                                }
                            }
                            if (snap.moveFlags & PMF_IN_VEHICLE) snap.vehicleId = carIt->second;
                            auto vit = vehicles_.find(carIt->second);
                            if (vit != vehicles_.end()) {
                                vit->second.locallyDriven = snap.seatIndex == 0 ||
                                    (snap.seatIndex > 0 && vit->second.localAuthority);
                                if (vit->second.locallyDriven) {
                                    VehicleStateSnapshot full = vit->second.targetState;
                                    full.entityId = carIt->second;
                                    bool localHornNow = false;
                                    bool localHandbrakeNow = false;
                                    bool scanSlowEx = (nowMs >= nextVehExScanMs_);
                                    if (scanSlowEx) nextVehExScanMs_ = nowMs + 100;
                                    if (snap.seatIndex == 0) {
                                        if (auto fnHorn = ResolveNative(HASH_IS_PLAYER_PRESSING_HORN)) {
                                            localHornNow = InvokeNativeRet<int>(fnHorn, 0, uint32_t(0)) != 0;
                                        }
                                        if (lastHeadlightCar_ != carHandle) {
                                            lastHeadlightCar_ = carHandle;
                                            localHeadlightsOn_ = (full.flags & VF_LIGHTS_ON) != 0;
                                        }
                                        HWND fgH = GetForegroundWindow();
                                        HWND rootH = g_gameHwnd ? GetAncestor(g_gameHwnd, GA_ROOT) : nullptr;
                                        bool fgVeh = g_gameHwnd && (fgH == g_gameHwnd || (rootH && fgH == rootH)) &&
                                                     !IsInputCaptured() && !nuiMouseActive_ && !scriptMenuActive_ && !menuOpen_;
                                        bool hDown = fgVeh && ((GetAsyncKeyState('H') & 0x8000) != 0);
                                        if (hDown && !prevHKey_) {
                                            localHeadlightsOn_ = !localHeadlightsOn_;
                                        }
                                        prevHKey_ = hDown;
                                        localHandbrakeNow = fgVeh && ((GetAsyncKeyState(VK_SPACE) & 0x8000) != 0);
                                    } else {
                                        prevHKey_ = false;
                                    }
                                    ReadFullVehicleSnapshot(*this, carHandle, nowMs, full,
                                                            (version_ == GameVersion::IV_1070) ? baseAddr_ : 0,
                                                            localHornNow, localHeadlightsOn_, localHandbrakeNow, scanSlowEx);
                                    if (lastDamageVehId_ != full.entityId) {
                                        lastDamageVehId_ = full.entityId;
                                        lastDamageVehHp_ = full.health;
                                    } else if (lastDamageVehHp_ - full.health >= 35.0f) {
                                        float drop = lastDamageVehHp_ - full.health;
                                        lastDamageVehHp_ = full.health;
                                        localVehDamages_.push_back({full.entityId, {0.0f, 1.4f, 0.2f}, drop});
                                        if (localVehDamages_.size() > 16) localVehDamages_.pop_front();
                                    } else {
                                        lastDamageVehHp_ = full.health;
                                    }
                                    if (hasPrevLocalVehRot_ && lastLocalVehSampleMs_ > 0 && nowMs > lastLocalVehSampleMs_ &&
                                        cachedLocalVehState_.entityId == full.entityId) {
                                        full.velocity = CheckedVelocity(full.velocity, full.position - cachedLocalVehState_.position,
                                            float(nowMs-lastLocalVehSampleMs_)*.001f, 160.f);
                                        float dt = static_cast<float>(nowMs - lastLocalVehSampleMs_) * 0.001f;
                                        if (dt > 0.005f && dt < 0.5f) {
                                            auto angDiff = [](float a, float b) {
                                                return std::fmod(b - a + 540.0f, 360.0f) - 180.0f;
                                            };
                                            full.angularVelocity = {
                                                angDiff(prevLocalVehRot_.x, full.rotation.x) / dt,
                                                angDiff(prevLocalVehRot_.y, full.rotation.y) / dt,
                                                angDiff(prevLocalVehRot_.z, full.rotation.z) / dt
                                            };
                                        }
                                    }
                                    prevLocalVehRot_ = full.rotation;
                                    hasPrevLocalVehRot_ = true;
                                    lastLocalVehSampleMs_ = nowMs;
                                    vit->second.targetState = full;
                                    cachedLocalVehState_ = full;
                                    hasCachedLocalVehState_ = true;
                                    if (snap.seatIndex == 0) {
                                        lastDrivenCarHandle_ = carHandle;
                                        lastDrivenCarVel_ = full.velocity;
                                        lastDrivenCarMs_ = nowMs;
                                    }
                                } else {
                                    hasPrevLocalVehRot_ = false;
                                    uint8_t drRadio = vit->second.targetState.radioStation;
                                    if (drRadio != 255 && drRadio != lastSyncedPassRadio_) {
                                        if (auto fnRetune = ResolveNative(HASH_RETUNE_RADIO_STATION)) {
                                            InvokeNativeVoid(fnRetune, static_cast<uint32_t>(drRadio));
                                        }
                                        lastSyncedPassRadio_ = drRadio;
                                    }
                                }
                            }
                        } else if (snap.seatIndex == 0) {
                            requestVehicleNetSync(carHandle);
                        }
                    } else {
                        hasPrevLocalVehRot_ = false;
                    }
                } else {
                    if ((snap.moveFlags & PMF_ENTERING_VEH) == 0 && !hasPendingVehCreate_) {
                        localEnteringVehHandle_ = 0;
                    }
                    prevHKey_ = false;
                    hasPrevLocalVehRot_ = false;
                    lastSyncedPassRadio_ = 255;
                    // Capture doors opened/broken on foot on nearby unoccupied network cars.
                    if (nowMs >= nextDoorScanMs_) {
                        nextDoorScanMs_ = nowMs + 100;
                        auto fnCarPos = ResolveNative(HASH_GET_CAR_COORDINATES);
                        for (auto& [vid, vh] : vehicles_) {
                            if (vh.pendingDelete || !vehExists(vh.nativeHandle)) continue;
                            if (vh.targetState.ownerPlayerId != INVALID_PLAYER_ID &&
                                vh.targetState.driverPlayerId != INVALID_PLAYER_ID) continue;
                            float cx = vh.targetState.position.x, cy = vh.targetState.position.y, cz = vh.targetState.position.z;
                            if (fnCarPos) InvokeNativeVoid(fnCarPos, vh.nativeHandle, &cx, &cy, &cz);
                            float d2 = (cx - x)*(cx - x) + (cy - y)*(cy - y) + (cz - z)*(cz - z);
                            if (d2 > 36.0f) continue;
                            VehicleStateSnapshot probed = vh.targetState;
                            probed.entityId = vid;
                            ReadFullVehicleSnapshot(*this, vh.nativeHandle, nowMs, probed);
                            if (probed.doorOpenMask != vh.targetState.doorOpenMask ||
                                probed.doorDamagedMask != vh.targetState.doorDamagedMask ||
                                std::memcmp(probed.doorAngle, vh.targetState.doorAngle, sizeof(probed.doorAngle)) != 0) {
                                vh.targetState.doorOpenMask = probed.doorOpenMask;
                                vh.targetState.doorDamagedMask = probed.doorDamagedMask;
                                std::memcpy(vh.targetState.doorAngle, probed.doorAngle, sizeof(probed.doorAngle));
                                cachedLocalVehState_ = probed;
                                hasCachedLocalVehState_ = true;
                                break;
                            }
                        }
                    }
                }

                if (!hasCachedLocalState_) {
                    AdapterLog("[Adapter] Local ped active, handle=" + std::to_string(ped) +
                               " pos=(" + std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(z) + ")");
                }
                actions_.Update(snap,nowMs);
                cachedLocalState_ = snap;
                hasCachedLocalState_ = true;
            }
        }
    }

    g_syncPhase = "syncVehicles";
    auto fnCreateCar = ResolveNative(HASH_CREATE_CAR);
    auto fnDeleteCar = ResolveNative(HASH_DELETE_CAR);
    auto fnSetCarCoordsNoOff = ResolveNative(HASH_SET_CAR_COORDS_NO_OFF);
    auto fnSetCarCoords = ResolveNative(HASH_SET_CAR_COORDINATES);
    auto fnSetCarHeading = ResolveNative(HASH_SET_CAR_HEADING);
    auto fnSetCarQuat = ResolveNative(HASH_SET_VEHICLE_QUATERNION);
    auto fnGetCarCoords = ResolveNative(HASH_GET_CAR_COORDINATES);
    auto fnSetCarColours = ResolveNative(HASH_CHANGE_CAR_COLOUR);
    auto fnSetExtraColours = ResolveNative(HASH_SET_EXTRA_CAR_COLOURS);
    auto fnSetCarHealth = ResolveNative(HASH_SET_CAR_HEALTH);
    auto fnSetEngHealth = ResolveNative(HASH_SET_ENGINE_HEALTH);
    auto fnSwitchSiren = ResolveNative(HASH_SWITCH_CAR_SIREN);
    auto fnSetEngineOn = ResolveNative(HASH_SET_CAR_ENGINE_ON);
    auto fnForceLights = ResolveNative(HASH_FORCE_CAR_LIGHTS);
    auto fnLockDoors = ResolveNative(HASH_LOCK_CAR_DOORS);
    auto fnOpenDoor = ResolveNative(HASH_OPEN_CAR_DOOR);
    auto fnShutDoor = ResolveNative(HASH_SHUT_CAR_DOOR);
    auto fnBreakDoor = ResolveNative(HASH_BREAK_CAR_DOOR);
    auto fnBurstTyre = ResolveNative(HASH_BURST_CAR_TYRE);
    auto fnExplodeCar = ResolveNative(HASH_EXPLODE_CAR);
    auto fnSetFwdSpeed = ResolveNative(HASH_SET_CAR_FORWARD_SPEED);
    auto fnGetMaxPassengers = ResolveNative(HASH_GET_MAX_PASSENGERS);

    uint32_t contactPed = 0;
    Vec3 contactPos{};
    if (!preloadStandby_.load()) {
        auto getPlayer = ResolveNative(HASH_GET_PLAYER_CHAR);
        auto getCoords = ResolveNative(HASH_GET_CHAR_COORDINATES);
        if (getPlayer && getCoords) {
            InvokeNativeVoid(getPlayer, uint32_t(0), &contactPed);
            if (contactPed) InvokeNativeVoid(getCoords, contactPed, &contactPos.x, &contactPos.y, &contactPos.z);
        }
    }
    auto applyContact = [&](int amount, bool knockdown, Vec3 velocity, uint64_t cooldownMs = 400) {
        uint64_t now = UdpSocket::NowMs();
        if (!contactPed || now - lastLocalContactMs_ < cooldownMs) return;
        auto getHealth = ResolveNative(HASH_GET_CHAR_HEALTH);
        auto damage = ResolveNative(0x6045426E);
        if (!getHealth || !damage) return;
        uint32_t health = 0;
        InvokeNativeVoid(getHealth, contactPed, &health);
        if (!health || health > 10000) return;
        lastLocalContactMs_ = now;
        InvokeNativeVoid(damage, contactPed, amount, uint32_t(0));
        uint32_t postHealth = health;
        InvokeNativeVoid(getHealth, contactPed, &postHealth);
        if (postHealth >= health) {
            if (auto setHp = ResolveNative(HASH_SET_CHAR_HEALTH)) {
                int nextHp = std::max(0, static_cast<int>(health) - amount);
                InvokeNativeVoid(setHp, contactPed, nextHp);
            }
        }
        if (knockdown && health > uint32_t(amount)) {
            if (!InvokeNativeRet<int>(ResolveNative(0x3E251ADE), 0, contactPed))
                InvokeNativeVoid(ResolveNative(0x1A0F56C5), contactPed, 100, 1000, 0, 1, 1, 0);
            InvokeNativeVoid(ResolveNative(HASH_SET_CHAR_VELOCITY), contactPed,
                             velocity.x, velocity.y, velocity.z);
        }
    };

    // Apply server-validated attacker-side impact events (vehicle ram, melee, bullet latency compensation)
    {
        uint64_t nowImp = UdpSocket::NowMs();
        while (!incomingImpacts_.empty()) {
            auto imp = incomingImpacts_.front();
            incomingImpacts_.pop_front();
            if (!contactPed || nowImp - imp.receivedMs > 1200) continue;
            if (imp.hitKind == 3) {
                applyContact(std::clamp(static_cast<int>(imp.damage), 4, 45), true, imp.impulse, 420);
            } else if (imp.hitKind == 1) {
                applyContact(std::clamp(static_cast<int>(imp.damage), 4, 30), false, {}, 280);
            } else if (imp.hitKind == 2) {
                if (nowImp - lastLocalHpDropMs_ >= 240 && nowImp - lastBulletImpactMs_ >= 90) {
                    lastBulletImpactMs_ = nowImp;
                    applyContact(std::clamp(static_cast<int>(imp.damage), 4, 45), false, {}, 90);
                }
            }
        }
    }

    for (auto it = vehicles_.begin(); it != vehicles_.end();) {
        auto& vh = it->second;
        if (vh.pendingDelete) {
            if (vh.deleteDelayTicks > 0) {
                --vh.deleteDelayTicks;
                ++it;
                continue;
            }
            if (vh.nativeHandle) {
                requestedCarHandles_.erase(vh.nativeHandle);
                localCarToNetId_.erase(vh.nativeHandle);
                if (vehExists(vh.nativeHandle)) {
                    if (fnMarkCarNoNeed) InvokeNativeVoid(fnMarkCarNoNeed, reinterpret_cast<uint32_t>(&vh.nativeHandle));
                    else if (fnDeleteCar) InvokeNativeVoid(fnDeleteCar, reinterpret_cast<uint32_t>(&vh.nativeHandle));
                }
            }
            it = vehicles_.erase(it);
            continue;
        }
        // Guard against ambient engine cleanup removing a tracked vehicle
        if (vh.nativeHandle != 0 && !vehExists(vh.nativeHandle)) {
            requestedCarHandles_.erase(vh.nativeHandle);
            localCarToNetId_.erase(vh.nativeHandle);
            vh.lastHealth = vh.lastEngineHealth = -1;
            vh.nativeHandle = 0;
            vh.colorsApplied = false;
        }
        if (vh.nativeHandle == 0 && fnCreateCar) {
            uint32_t model = vh.targetState.modelHash ? vh.targetState.modelHash : DEFAULT_VEHICLE_MODEL;
            if (RequestAndCheckModel(model)) {
                uint32_t handle = 0;
                InvokeNativeVoid(fnCreateCar, model, vh.targetState.position.x, vh.targetState.position.y,
                                 vh.targetState.position.z, reinterpret_cast<uint32_t>(&handle), uint32_t(1));
                if (vehExists(handle)) {
                    vh.nativeHandle = handle;
                    localCarToNetId_[handle] = it->first;
                    if (fnSetCarMission) InvokeNativeVoid(fnSetCarMission, handle);
                    if (fnSetCarColours) {
                        InvokeNativeVoid(fnSetCarColours, handle,
                                         static_cast<uint32_t>(vh.targetState.colorPrimary),
                                         static_cast<uint32_t>(vh.targetState.colorSecondary));
                    }
                    if (fnSetExtraColours) {
                        InvokeNativeVoid(fnSetExtraColours, handle,
                                         static_cast<uint32_t>(vh.targetState.colorExtra1),
                                         static_cast<uint32_t>(vh.targetState.colorExtra2));
                    }
                    if (fnSetCarQuat && vh.targetState.quaternion.IsFinite() && vh.targetState.quaternion.NormSq() > 0.01f) {
                        Quat q = vh.targetState.quaternion.Normalized();
                        InvokeNativeVoid(fnSetCarQuat, handle, q.x, q.y, q.z, q.w);
                    } else if (fnSetCarHeading) {
                        InvokeNativeVoid(fnSetCarHeading, handle, vh.targetState.rotation.z);
                    }
                    vh.colorsApplied = true;
                    vh.lastColors[0] = vh.targetState.colorPrimary;
                    vh.lastColors[1] = vh.targetState.colorSecondary;
                    vh.lastColors[2] = vh.targetState.colorExtra1;
                    vh.lastColors[3] = vh.targetState.colorExtra2;
                }
            }
        } else if (vh.nativeHandle != 0 && !vh.locallyDriven && vh.nativeHandle != localEnteringVehHandle_) {
            const auto& ts = vh.targetState;
            if (contactPed && !vh.localAuthority && !(ts.flags & VF_DEAD)) {
                Vec3 deltaNow = contactPos - ts.position;
                Vec3 deltaLead = contactPos - (ts.position + ts.velocity * 0.08f);
                float speed = ts.velocity.Length();
                float approach = deltaNow.x * ts.velocity.x + deltaNow.y * ts.velocity.y;
                float hDistSqNow = deltaNow.x * deltaNow.x + deltaNow.y * deltaNow.y;
                float hDistSqLead = deltaLead.x * deltaLead.x + deltaLead.y * deltaLead.y;
                bool closeOverlap = (std::min(hDistSqNow, hDistSqLead) < 2.25f * 2.25f) &&
                                    (std::abs(deltaNow.z) < 1.4f) && (speed > 3.5f) && (approach > 1.0f);
                if (speed > 1.8f && deltaNow.LengthSq() < 49.f && approach > 0.f &&
                    !InvokeNativeRet<int>(ResolveNative(HASH_IS_CHAR_IN_ANY_CAR), 0, contactPed) &&
                    (closeOverlap || InvokeNativeRet<int>(ResolveNative(HASH_IS_CHAR_TOUCHING_VEH), 0, contactPed, vh.nativeHandle))) {
                    applyContact(std::clamp(int(speed * 2.2f), 6, 35), true,
                                 VehicleHitVelocity(ts.velocity, deltaNow), 420);
                }
            }
            uint32_t h = vh.nativeHandle;
            float cx = ts.position.x, cy = ts.position.y, cz = ts.position.z;
            if (fnGetCarCoords) {
                InvokeNativeVoid(fnGetCarCoords, h, reinterpret_cast<uint32_t>(&cx), reinterpret_cast<uint32_t>(&cy), reinterpret_cast<uint32_t>(&cz));
            }
            if (vh.kind == VehicleKind::Unknown) {
                if (InvokeNativeRet<int>(ResolveNative(0x57F46B33),0,ts.modelHash)) vh.kind = VehicleKind::Bike;
                else if (InvokeNativeRet<int>(ResolveNative(0x43CC0913),0,ts.modelHash)) vh.kind = VehicleKind::Boat;
                else if (InvokeNativeRet<int>(ResolveNative(0x62EA75E0),0,ts.modelHash) ||
                         InvokeNativeRet<int>(ResolveNative(0x176F4D4C),0,ts.modelHash)) vh.kind = VehicleKind::Aircraft;
                else vh.kind = VehicleKind::Road;
            }
            auto now = UdpSocket::NowMs();
            float dt = vh.lastUpdateMs ? (now - vh.lastUpdateMs)*.001f : .016f;
            vh.lastUpdateMs = now;
            auto cmd = DriveVehicle(ts,vh.kind,{cx,cy,cz},dt);
            ++deviations_;
            deviationSum_ += (ts.position-Vec3{cx,cy,cz}).Length();
            hardSnaps_ += cmd.snap;
            if (cmd.correct) {
                auto p = cmd.position;
                InvokeNativeVoid(fnSetCarCoordsNoOff ? fnSetCarCoordsNoOff : fnSetCarCoords,h,p.x,p.y,p.z);
            }
            if (fnSetCarQuat && ts.quaternion.IsFinite() && ts.quaternion.NormSq() > .01f) {
                Quat current{};
                InvokeNativeVoid(ResolveNative(HASH_GET_VEHICLE_QUATERNION), h,
                                 &current.x,&current.y,&current.z,&current.w);
                if (!current.IsFinite() || current.NormSq() < .01f) current = ts.quaternion;
                auto target = ts.quaternion.Normalized();
                float dot = current.x*target.x + current.y*target.y + current.z*target.z + current.w*target.w;
                if (cmd.snap || std::abs(dot) < .99999f) {
                    auto q = Quat::Slerp(current,target,cmd.blend);
                    InvokeNativeVoid(fnSetCarQuat,h,q.x,q.y,q.z,q.w);
                }
            } else if (fnSetCarHeading && cmd.correct) InvokeNativeVoid(fnSetCarHeading,h,ts.rotation.z);
            if (vh.kind != VehicleKind::Aircraft && !(ts.flags & (VF_IN_AIR | VF_DEAD)) &&
                std::abs(cmd.forwardSpeed) < 120.f &&
                (std::abs(cmd.forwardSpeed) > .1f || std::abs(vh.lastSpeed) > .1f)) {
                InvokeNativeVoid(fnSetFwdSpeed,h,cmd.forwardSpeed);
                vh.lastSpeed = cmd.forwardSpeed;
            }
            if (std::isfinite(ts.steeringAngle) &&
                (std::abs(ts.steeringAngle - vh.lastSteerAngle) > 0.01f || std::abs(ts.steeringAngle) > 0.01f)) {
                float clampedSteer = std::clamp(ts.steeringAngle, -1.0f, 1.0f);
                if (auto fnSteerBias = ResolveNative(HASH_SET_VEHICLE_STEER_BIAS)) {
                    InvokeNativeVoid(fnSteerBias, h, clampedSteer);
                }
                if (version_ == GameVersion::IV_1070 && baseAddr_) {
                    if (uintptr_t vehPtr = GetVehiclePtr1070(baseAddr_, h)) {
                        *reinterpret_cast<float*>(vehPtr + 0x10C4) = clampedSteer;
                        *reinterpret_cast<float*>(vehPtr + 0x10C8) = clampedSteer;
                    }
                }
                vh.lastSteerAngle = clampedSteer;
            }
            if (version_ == GameVersion::IV_1070 && baseAddr_) {
                if (uintptr_t vehPtr = GetVehiclePtr1070(baseAddr_, h)) {
                    if (std::isfinite(ts.throttle)) {
                        *reinterpret_cast<float*>(vehPtr + 0x10D8) = std::clamp(ts.throttle, -1.0f, 1.0f);
                    }
                    if (std::isfinite(ts.brake)) {
                        *reinterpret_cast<float*>(vehPtr + 0x10CC) = std::clamp(ts.brake, 0.0f, 1.0f);
                    }
                }
            }
            bool burnout = (ts.throttle > 0.25f && ts.brake > 0.25f && ts.velocity.Length() < 8.0f);
            if (burnout != vh.wasBurnout) {
                vh.wasBurnout = burnout;
                if (auto fnSkids = ResolveNative(HASH_SET_CAR_ALWAYS_SKIDS)) {
                    InvokeNativeVoid(fnSkids, h, uint32_t(burnout ? 1 : 0));
                }
                if (!burnout) {
                    uint32_t drv = 0;
                    if (auto fnDrv = ResolveNative(HASH_GET_DRIVER_OF_CAR)) {
                        InvokeNativeVoid(fnDrv, h, reinterpret_cast<uint32_t>(&drv));
                    }
                    if (drv) {
                        if (auto fnClr = ResolveNative(HASH_CLEAR_CHAR_TASKS)) {
                            InvokeNativeVoid(fnClr, drv);
                        }
                    }
                }
            }
            if (burnout && now >= vh.nextBurnoutMs) {
                uint32_t drv = 0;
                if (auto fnDrv = ResolveNative(HASH_GET_DRIVER_OF_CAR)) {
                    InvokeNativeVoid(fnDrv, h, reinterpret_cast<uint32_t>(&drv));
                }
                if (drv) {
                    if (auto fnTempAct = ResolveNative(HASH_TASK_CAR_TEMP_ACTION)) {
                        InvokeNativeVoid(fnTempAct, drv, h, uint32_t(30), uint32_t(150));
                    }
                }
                vh.nextBurnoutMs = now + 100;
            }
            if (!vh.colorsApplied ||
                vh.lastColors[0] != ts.colorPrimary || vh.lastColors[1] != ts.colorSecondary ||
                vh.lastColors[2] != ts.colorExtra1 || vh.lastColors[3] != ts.colorExtra2) {
                if (fnSetCarColours) InvokeNativeVoid(fnSetCarColours, h, static_cast<uint32_t>(ts.colorPrimary), static_cast<uint32_t>(ts.colorSecondary));
                if (fnSetExtraColours) InvokeNativeVoid(fnSetExtraColours, h, static_cast<uint32_t>(ts.colorExtra1), static_cast<uint32_t>(ts.colorExtra2));
                vh.colorsApplied = true;
                vh.lastColors[0] = ts.colorPrimary;
                vh.lastColors[1] = ts.colorSecondary;
                vh.lastColors[2] = ts.colorExtra1;
                vh.lastColors[3] = ts.colorExtra2;
            }
            if (ts.health >= 995.0f && vh.lastHealth > 0.0f && vh.lastHealth < 900.0f) {
                if (auto fnFixCar = ResolveNative(HASH_FIX_CAR)) {
                    InvokeNativeVoid(fnFixCar, h);
                }
            }
            if (fnSetCarHealth && ts.health > 0.0f && ts.health != vh.lastHealth) {
                vh.lastHealth = ts.health;
                InvokeNativeVoid(fnSetCarHealth, h, static_cast<uint32_t>(ts.health));
            }
            if (fnSetEngHealth && vh.lastEngineHealth != ts.engineHealth) {
                vh.lastEngineHealth = ts.engineHealth;
                InvokeNativeVoid(fnSetEngHealth, h, ts.engineHealth);
            }
            if ((vh.lastFlags ^ ts.flags) & VF_SIREN_ON) {
                if (fnSwitchSiren) InvokeNativeVoid(fnSwitchSiren, h, uint32_t((ts.flags & VF_SIREN_ON) ? 1 : 0));
            }
            if ((vh.lastFlags ^ ts.flags) & VF_SIREN_NO_DRIVER) {
                if (auto fnSirenNoDrv = ResolveNative(HASH_SET_SIREN_NO_DRIVER)) {
                    InvokeNativeVoid(fnSirenNoDrv, h, uint32_t((ts.flags & VF_SIREN_NO_DRIVER) ? 1 : 0));
                }
            }
            if ((vh.lastFlags ^ ts.flags) & VF_INTERIOR_LIGHT) {
                if (auto fnIntLt = ResolveNative(HASH_SET_VEH_INTERIORLIGHT)) {
                    InvokeNativeVoid(fnIntLt, h, uint32_t((ts.flags & VF_INTERIOR_LIGHT) ? 1 : 0));
                }
            }
            if ((vh.lastFlags ^ ts.flags) & VF_ALARM) {
                if (auto fnSetAlm = ResolveNative(HASH_SET_VEH_ALARM)) {
                    InvokeNativeVoid(fnSetAlm, h, uint32_t((ts.flags & VF_ALARM) ? 1 : 0));
                }
                if (ts.flags & VF_ALARM) {
                    if (auto fnTrigAlm = ResolveNative(HASH_TRIGGER_VEH_ALARM)) {
                        InvokeNativeVoid(fnTrigAlm, h);
                    }
                }
            }
            if (vh.kind == VehicleKind::Aircraft && (ts.flags & VF_ENGINE_ON) && now >= vh.nextHeliBladesMs) {
                if (auto fnHeli = ResolveNative(HASH_SET_HELI_BLADES_FULL)) {
                    InvokeNativeVoid(fnHeli, h);
                }
                vh.nextHeliBladesMs = now + 200;
            }
            bool handbrakeNow = (ts.flags & VF_HANDBRAKE) != 0;
            if (handbrakeNow && !burnout && ts.velocity.Length() > 6.0f && now >= vh.nextHandbrakeMs) {
                uint32_t drv = 0;
                if (auto fnDrv = ResolveNative(HASH_GET_DRIVER_OF_CAR)) {
                    InvokeNativeVoid(fnDrv, h, reinterpret_cast<uint32_t>(&drv));
                }
                if (drv) {
                    if (auto fnTempAct = ResolveNative(HASH_TASK_CAR_TEMP_ACTION)) {
                        InvokeNativeVoid(fnTempAct, drv, h, uint32_t(22), uint32_t(120));
                    }
                }
                vh.nextHandbrakeMs = now + 100;
                vh.wasHandbrake = true;
            } else if (!handbrakeNow && vh.wasHandbrake) {
                vh.wasHandbrake = false;
                uint32_t drv = 0;
                if (auto fnDrv = ResolveNative(HASH_GET_DRIVER_OF_CAR)) {
                    InvokeNativeVoid(fnDrv, h, reinterpret_cast<uint32_t>(&drv));
                }
                if (drv) {
                    if (auto fnClr = ResolveNative(HASH_CLEAR_CHAR_TASKS)) {
                        InvokeNativeVoid(fnClr, drv);
                    }
                }
            }
            if ((vh.lastFlags ^ ts.flags) & VF_ENGINE_ON) {
                if (fnSetEngineOn) InvokeNativeVoid(fnSetEngineOn, h, uint32_t((ts.flags & VF_ENGINE_ON) ? 1 : 0), uint32_t(1));
            }
            if ((vh.lastFlags ^ ts.flags) & VF_LIGHTS_ON) {
                if (fnForceLights) InvokeNativeVoid(fnForceLights, h, uint32_t((ts.flags & VF_LIGHTS_ON) ? 2 : 1));
            }
            if ((ts.flags & VF_HORN_ON) && now >= vh.nextHornMs) {
                if (auto fnSoundHorn = ResolveNative(HASH_SOUND_CAR_HORN)) {
                    InvokeNativeVoid(fnSoundHorn, h, uint32_t(140));
                    vh.nextHornMs = now + 100;
                }
            }
            if ((vh.lastFlags ^ ts.flags) & VF_BURNING) {
                if (ts.flags & VF_BURNING) {
                    if (auto fnStartFire = ResolveNative(HASH_START_CAR_FIRE)) {
                        InvokeNativeVoid(fnStartFire, h);
                    }
                } else {
                    if (auto fnExtFire = ResolveNative(HASH_EXTINGUISH_CAR_FIRE)) {
                        InvokeNativeVoid(fnExtFire, h);
                    }
                }
            }
            if (vh.lastLockStatus != ts.lockStatus) {
                if (fnLockDoors) InvokeNativeVoid(fnLockDoors, h, static_cast<uint32_t>(ts.lockStatus));
                vh.lastLockStatus = ts.lockStatus;
            }
            uint8_t dmgDiff = vh.lastDoorDamagedMask ^ ts.doorDamagedMask;
            auto fnGetDoorAngle = ResolveNative(HASH_GET_DOOR_ANGLE_RATIO);
            auto fnCtrlDoor = ResolveNative(HASH_CONTROL_CAR_DOOR);
            auto fnGettingInCheck = ResolveNative(HASH_IS_CHAR_GETTING_IN_CAR);
            bool pedEnteringThisCar = false;
            if (fnGettingInCheck) {
                if (contactPed && InvokeNativeRet<int>(fnGettingInCheck, 0, contactPed) != 0) {
                    uint32_t uCar = 0;
                    if (auto fnGetUsing = ResolveNative(HASH_GET_CAR_CHAR_IS_USING)) {
                        InvokeNativeVoid(fnGetUsing, contactPed, &uCar);
                        if (uCar == h) pedEnteringThisCar = true;
                    }
                }
                if (!pedEnteringThisCar) {
                    for (const auto& [rpid, rp] : remotePeds_) {
                        if (rp.nativeHandle && rp.targetState.vehicleId == it->first &&
                            InvokeNativeRet<int>(fnGettingInCheck, 0, rp.nativeHandle) != 0) {
                            pedEnteringThisCar = true;
                            break;
                        }
                    }
                }
            }
            for (int d = 0; d < 6; ++d) {
                if ((dmgDiff & (1u << d)) && (ts.doorDamagedMask & (1u << d)) && fnBreakDoor) {
                    InvokeNativeVoid(fnBreakDoor, h, static_cast<uint32_t>(d), uint32_t(0));
                }
                if (ts.doorDamagedMask & (1u << d)) continue;
                if (pedEnteringThisCar && d < 4) continue;
                float targetAngle = static_cast<float>(ts.doorAngle[d]) / 255.0f;
                if ((ts.doorOpenMask & (1u << d)) && ts.doorAngle[d] == 0) targetAngle = 1.0f;
                float curAngle = 0.0f;
                if (fnGetDoorAngle) InvokeNativeVoid(fnGetDoorAngle, h, static_cast<uint32_t>(d), &curAngle);
                if (!std::isfinite(curAngle)) curAngle = 0.0f;
                bool wantOpen = (ts.doorOpenMask & (1u << d)) != 0 || targetAngle >= 0.06f;
                bool angleChanged = std::abs(static_cast<int>(ts.doorAngle[d]) - static_cast<int>(vh.lastDoorAngle[d])) >= 12;
                bool maskChanged = ((vh.lastDoorOpenMask ^ ts.doorOpenMask) & (1u << d)) != 0;
                if (wantOpen) {
                    if (targetAngle >= 0.88f) {
                        if (maskChanged || curAngle < 0.78f) {
                            if (fnOpenDoor) InvokeNativeVoid(fnOpenDoor, h, static_cast<uint32_t>(d));
                        }
                    } else if (fnCtrlDoor && (angleChanged || maskChanged || std::abs(curAngle - targetAngle) > 0.14f)) {
                        InvokeNativeVoid(fnCtrlDoor, h, static_cast<uint32_t>(d), uint32_t(0), targetAngle);
                    }
                } else if (maskChanged || vh.lastDoorAngle[d] >= 16 || curAngle > 0.10f) {
                    if (fnShutDoor) InvokeNativeVoid(fnShutDoor, h, static_cast<uint32_t>(d));
                }
                vh.lastDoorAngle[d] = ts.doorAngle[d];
            }
            vh.lastDoorOpenMask = ts.doorOpenMask;
            vh.lastDoorDamagedMask = ts.doorDamagedMask;

            uint8_t tyreDiff = vh.lastTyreBurstMask ^ ts.tyreBurstMask;
            auto fnFixTyre = ResolveNative(HASH_FIX_CAR_TYRE);
            for (int t = 0; t < 8; ++t) {
                if ((tyreDiff & (1u << t)) && (ts.tyreBurstMask & (1u << t)) && fnBurstTyre) {
                    InvokeNativeVoid(fnBurstTyre, h, static_cast<uint32_t>(t));
                } else if ((tyreDiff & (1u << t)) && !(ts.tyreBurstMask & (1u << t)) && fnFixTyre) {
                    InvokeNativeVoid(fnFixTyre, h, static_cast<uint32_t>(t));
                }
            }
            vh.lastTyreBurstMask = ts.tyreBurstMask;

            uint8_t winDiff = vh.lastWindowBrokenMask ^ ts.windowBrokenMask;
            if (winDiff) {
                if (auto fnSmashWin = ResolveNative(HASH_SMASH_CAR_WINDOW)) {
                    for (int w = 0; w < 6; ++w) {
                        if ((winDiff & (1u << w)) && (ts.windowBrokenMask & (1u << w))) {
                            InvokeNativeVoid(fnSmashWin, h, static_cast<uint32_t>(w));
                        }
                    }
                }
                vh.lastWindowBrokenMask = ts.windowBrokenMask;
            }
            if (!vh.extrasApplied || vh.lastExtrasMask != ts.extrasMask) {
                if (auto fnTurnExtra = ResolveNative(HASH_TURN_OFF_VEH_EXTRA)) {
                    for (int e = 1; e <= 12; ++e) {
                        bool on = (ts.extrasMask & (1u << (e - 1))) != 0;
                        InvokeNativeVoid(fnTurnExtra, h, static_cast<uint32_t>(e), uint32_t(on ? 0 : 1));
                    }
                }
                vh.extrasApplied = true;
                vh.lastExtrasMask = ts.extrasMask;
            }
            if (ts.livery != vh.lastLivery) {
                if (auto fnSetLiv = ResolveNative(HASH_SET_CAR_LIVERY)) {
                    InvokeNativeVoid(fnSetLiv, h, static_cast<uint32_t>(ts.livery));
                }
                vh.lastLivery = ts.livery;
            }
            if (std::abs(static_cast<int>(ts.dirtLevel) - static_cast<int>(vh.lastDirtLevel)) >= 4) {
                if (auto fnSetDirt = ResolveNative(HASH_SET_VEH_DIRT_LEVEL)) {
                    InvokeNativeVoid(fnSetDirt, h, static_cast<float>(ts.dirtLevel) / 16.0f);
                }
                vh.lastDirtLevel = ts.dirtLevel;
            }

            bool isDead = (ts.flags & VF_DEAD) != 0;
            if (isDead && !vh.wasDead && fnExplodeCar) {
                InvokeNativeVoid(fnExplodeCar, h, uint32_t(1), uint32_t(0));
            }
            vh.wasDead = isDead;
            vh.lastFlags = ts.flags;
        }
        ++it;
    }

    g_syncPhase = "syncPeds";
    auto fnCreateChar = ResolveNative(HASH_CREATE_CHAR);
    auto fnDeleteChar = ResolveNative(HASH_DELETE_CHAR);
    auto fnSetCharCoordsNoOff = ResolveNative(HASH_SET_CHAR_COORDS_NO_OFF);
    auto fnSetCharCoords = ResolveNative(HASH_SET_CHAR_COORDINATES);
    auto fnSetCharHeading = ResolveNative(HASH_SET_CHAR_HEADING);
    auto fnSetCharVel = ResolveNative(HASH_SET_CHAR_VELOCITY);
    auto fnTaskJump = ResolveNative(HASH_TASK_JUMP);
    auto fnGetCoords = ResolveNative(HASH_GET_CHAR_COORDINATES);
    auto fnSetBlocking = ResolveNative(HASH_SET_BLOCKING_NON_TEMP);
    auto fnWarpCar = ResolveNative(HASH_WARP_CHAR_INTO_CAR);
    auto fnWarpPassenger = ResolveNative(HASH_WARP_INTO_PASSENGER);
    auto fnWarpFromCar = ResolveNative(HASH_WARP_FROM_CAR_COORD);
    auto fnIsInAnyCar = ResolveNative(HASH_IS_CHAR_IN_ANY_CAR);
    auto fnIsInCar = ResolveNative(HASH_IS_CHAR_IN_CAR);
    auto fnIsSittingInCar = ResolveNative(HASH_IS_CHAR_SITTING_IN_CAR);
    auto fnGettingInCar = ResolveNative(HASH_IS_CHAR_GETTING_IN_CAR);
    auto fnGetDriver = ResolveNative(HASH_GET_DRIVER_OF_CAR);
    auto fnGiveWeapon = ResolveNative(HASH_GIVE_WEAPON_TO_CHAR);
    auto fnSetWeapon = ResolveNative(HASH_SET_CURRENT_WEAPON);
    auto fnSetHealth = ResolveNative(HASH_SET_CHAR_HEALTH);
    auto fnGetArmour = ResolveNative(HASH_GET_CHAR_ARMOUR);
    auto fnAddArmour = ResolveNative(HASH_ADD_ARMOUR_TO_CHAR);
    auto fnSetDuck = ResolveNative(HASH_SET_CHAR_DUCKING);
    auto fnToggleDuck = ResolveNative(HASH_TASK_TOGGLE_DUCK);
    auto fnAimCoord = ResolveNative(HASH_TASK_AIM_GUN_AT_COORD);
    auto fnShootCoord = ResolveNative(HASH_TASK_SHOOT_AT_COORD);
    auto fnClearTasks = ResolveNative(HASH_CLEAR_CHAR_TASKS);
    auto fnClearSecTask = ResolveNative(HASH_CLEAR_CHAR_SEC_TASK);
    auto fnIsGettingUp = ResolveNative(HASH_IS_CHAR_GETTING_UP);
    auto fnGetCharSpeed = ResolveNative(HASH_GET_CHAR_SPEED);
    auto fnGetPedHeading = ResolveNative(HASH_GET_CHAR_HEADING);
    auto fnSetDesiredHeading = ResolveNative(HASH_SET_CHAR_DESIRED_HEAD);
    auto fnTaskAchieveHeading = ResolveNative(HASH_TASK_ACHIEVE_HEADING);
    auto fnDefVar = ResolveNative(HASH_SET_CHAR_VARIATION_DEF);
    auto fnFakeName = ResolveNative(HASH_GIVE_PED_FAKE_NAME);
    auto fnAddBlip = ResolveNative(HASH_ADD_BLIP_FOR_CHAR);
    auto fnRemBlip = ResolveNative(HASH_REMOVE_BLIP);
    auto fnSetInvinc = ResolveNative(HASH_SET_CHAR_INVINCIBLE);
    auto fnGoStraight = ResolveNative(HASH_TASK_GO_STRAIGHT);
    auto fnSetAmmo = ResolveNative(HASH_SET_CHAR_AMMO);
    auto fnMoveSpeed = ResolveNative(0x5DC456DE);
    const auto shotNow = UdpSocket::NowMs();
    std::erase_if(pendingShots_, [shotNow](const auto& shot) { return shotNow - shot.created > 350; });

    for (auto it = remotePeds_.begin(); it != remotePeds_.end();) {
        auto& rp = it->second;
        if (rp.pendingDelete) {
            if (rp.blipHandle && fnRemBlip) {
                InvokeNativeVoid(fnRemBlip, rp.blipHandle);
            }
            if (rp.nativeHandle && charExists(rp.nativeHandle) && fnDeleteChar) {
                InvokeNativeVoid(fnDeleteChar, reinterpret_cast<uint32_t>(&rp.nativeHandle));
            }
            it = remotePeds_.erase(it);
            metaDirty = true;
            continue;
        }

        bool respawning = rp.wasDead && rp.targetState.health>0 && !(rp.targetState.moveFlags & PMF_DEAD);
        if (respawning || (rp.nativeHandle != 0 && !charExists(rp.nativeHandle))) {
            if (rp.blipHandle && fnRemBlip) InvokeNativeVoid(fnRemBlip,rp.blipHandle);
            if (respawning && rp.nativeHandle && charExists(rp.nativeHandle) && fnDeleteChar)
                InvokeNativeVoid(fnDeleteChar,&rp.nativeHandle);
            RemotePedHandle fresh;
            fresh.name=rp.name;
            fresh.targetState=rp.targetState;
            rp=std::move(fresh);
            metaDirty = true;
        }

        if (rp.nativeHandle == 0 && fnCreateChar) {
            uint64_t nowMs = UdpSocket::NowMs();
            if (nowMs < rp.nextSpawnAttemptMs) {
                ++it;
                continue;
            }
            bool hasValidPos = (rp.targetState.position.x != 0.0f ||
                                rp.targetState.position.y != 0.0f ||
                                rp.targetState.position.z != 0.0f);
            if (!hasValidPos) {
                ++it;
                continue;
            }
            uint32_t model = (rp.targetState.modelHash && rp.targetState.modelHash != 0x6F0783F5)
                             ? rp.targetState.modelHash
                             : DEFAULT_MP_PED_MODEL;
            if (RequestAndCheckModel(model)) {
                rp.nextSpawnAttemptMs = nowMs + 2000;
                uint32_t handle = 0;
                float groundZ = rp.targetState.position.z - 1.0f;
                InvokeNativeVoid(fnCreateChar, uint32_t(1), model, rp.targetState.position.x, rp.targetState.position.y, groundZ,
                                 reinterpret_cast<uint32_t>(&handle), uint32_t(1));
                if (charExists(handle)) {
                    rp.nativeHandle = handle;
                    if (fnSetCharMission) InvokeNativeVoid(fnSetCharMission, handle);
                    if (fnDefVar) InvokeNativeVoid(fnDefVar, handle);
                    if (fnSetBlocking) InvokeNativeVoid(fnSetBlocking, handle, uint32_t(1));
                    if (fnBlockHeadIk) InvokeNativeVoid(fnBlockHeadIk, handle, uint32_t(1));
                    if (fnSetInvinc) InvokeNativeVoid(fnSetInvinc, handle, uint32_t(1));
                    if (auto fnNoDrag = ResolveNative(HASH_SET_CHAR_CANT_DRAG_OUT)) {
                        InvokeNativeVoid(fnNoDrag, handle, uint32_t(1));
                    }
                    if (fnFakeName && !rp.name.empty()) {
                        InvokeNativeVoid(fnFakeName, handle, reinterpret_cast<uint32_t>(rp.name.c_str()),
                                         uint32_t(255), uint32_t(255), uint32_t(255), uint32_t(255));
                    }
                    if (fnAddBlip) {
                        uint32_t blip = 0;
                        InvokeNativeVoid(fnAddBlip, handle, reinterpret_cast<uint32_t>(&blip));
                        rp.blipHandle = blip;
                    }
                    AdapterLog("[Adapter] Spawned remote ped player=" + std::to_string(it->first) +
                               " handle=" + std::to_string(handle) +
                               " blip=" + std::to_string(rp.blipHandle) +
                               " pos=(" + std::to_string(rp.targetState.position.x) + "," +
                               std::to_string(rp.targetState.position.y) + "," +
                               std::to_string(rp.targetState.position.z) + ")");
                    metaDirty = true;
                }
            }
        } else if (rp.nativeHandle != 0) {
            uint64_t nowMs = UdpSocket::NowMs();
            float groundZ = rp.targetState.position.z - 1.0f;

            // Attacker-side confirmed hit detection (eliminates "I hit on my screen, nothing on theirs")
            if (contactPed && !(rp.targetState.moveFlags & PMF_DEAD) && rp.targetState.health > 0.0f) {
                auto fnDmgByChar = ResolveNative(HASH_HAS_CHAR_DAMAGED_CHAR);
                auto fnDmgByCar = ResolveNative(HASH_HAS_CHAR_DAMAGED_CAR);
                auto fnDmgByWep = ResolveNative(HASH_HAS_CHAR_DAMAGED_WEP);
                auto fnTouchVeh = ResolveNative(HASH_IS_CHAR_TOUCHING_VEH);
                auto fnClrDmg = ResolveNative(HASH_CLEAR_LAST_DAMAGE_ENT);
                auto fnClrWep = ResolveNative(HASH_CLEAR_LAST_WEP_DMG);

                bool carHit = false;
                uint32_t activeCar = (nowMs - lastDrivenCarMs_ <= 220 && vehExists(lastDrivenCarHandle_)) ? lastDrivenCarHandle_ : 0;
                float carSpd = lastDrivenCarVel_.Length();
                if (activeCar && carSpd > 1.8f && rp.targetState.vehicleId == INVALID_ENTITY_ID) {
                    if ((fnDmgByCar && InvokeNativeRet<int>(fnDmgByCar, 0, rp.nativeHandle, activeCar) != 0) ||
                        (fnTouchVeh && InvokeNativeRet<int>(fnTouchVeh, 0, rp.nativeHandle, activeCar) != 0)) {
                        carHit = true;
                    } else if (InvokeNativeRet<int>(ResolveNative(0x16B24E79), 0, rp.nativeHandle) != 0 &&
                               !(rp.targetState.moveFlags & PMF_RAGDOLL)) {
                        float rx = 0, ry = 0, rz = 0;
                        if (fnGetCoords) InvokeNativeVoid(fnGetCoords, rp.nativeHandle, &rx, &ry, &rz);
                        Vec3 rpos{rx, ry, rz};
                        if ((rpos - cachedLocalVehState_.position).LengthSq() < 12.25f) {
                            carHit = true;
                        }
                    }
                }
                if (carHit && nowMs - rp.lastHitSentMs >= 450) {
                    rp.lastHitSentMs = nowMs;
                    Vec3 imp = VehicleHitVelocity(lastDrivenCarVel_, rp.targetState.position - cachedLocalVehState_.position);
                    float dmg = static_cast<float>(std::clamp(int(carSpd * 2.2f), 8, 35));
                    localImpacts_.push_back({it->first, 3, 0, dmg, imp});
                    if (localImpacts_.size() > 32) localImpacts_.pop_front();
                    if (fnClrDmg) InvokeNativeVoid(fnClrDmg, rp.nativeHandle);
                } else {
                    uint32_t lw = hasCachedLocalState_ ? cachedLocalState_.weaponHash : 0;
                    bool hitByMe = (fnDmgByChar && InvokeNativeRet<int>(fnDmgByChar, 0, rp.nativeHandle, contactPed, uint32_t(0)) != 0);
                    bool hitByWep = (!hitByMe && lw > 3 && fnDmgByWep && (cachedLocalState_.moveFlags & (PMF_FIRING | PMF_AIMING)) &&
                                     InvokeNativeRet<int>(fnDmgByWep, 0, rp.nativeHandle, lw) != 0);
                    if (hitByMe || hitByWep) {
                        if (fnClrDmg) InvokeNativeVoid(fnClrDmg, rp.nativeHandle);
                        if (fnClrWep) InvokeNativeVoid(fnClrWep, rp.nativeHandle);
                        uint8_t hKind = (lw <= 3) ? 1 : 2;
                        uint64_t cd = (hKind == 1) ? 280 : 85;
                        if (nowMs - rp.lastHitSentMs >= cd) {
                            rp.lastHitSentMs = nowMs;
                            float dmg = (lw == 0) ? 12.f : (lw <= 3 ? 18.f : ((lw >= 10 && lw <= 11) || lw == 16 || lw == 17 ? 26.f : 16.f));
                            localImpacts_.push_back({it->first, hKind, lw, dmg, {}});
                            if (localImpacts_.size() > 32) localImpacts_.pop_front();
                        }
                    }
                }
            }

            bool strikeHit = IsStrike(rp.targetState) && FindClip(rp.targetState);
            bool meleeFallback = !strikeHit && ((rp.targetState.moveFlags & PMF_MELEE) != 0) && !rp.wasMeleeActive;
            if (contactPed && (strikeHit || meleeFallback)) {
                const auto& state = rp.targetState;
                Vec3 delta = contactPos - state.position;
                float yaw = state.heading * .01745329252f;
                float forward = -std::sin(yaw)*delta.x + std::cos(yaw)*delta.y;
                bool inReach = delta.LengthSq() < 3.2f && std::abs(delta.z) < 1.35f && forward > -0.15f;
                if (strikeHit) {
                    bool newStrike = rp.contactClip != state.animNameHash ||
                                     state.animPhase + 18000 < rp.contactPhase;
                    if (newStrike) rp.contactPhase = 0;
                    constexpr uint16_t impactPhase = 24000;
                    bool impact = rp.contactPhase < impactPhase && state.animPhase >= impactPhase;
                    rp.contactClip = state.animNameHash;
                    rp.contactPhase = state.animPhase;
                    if (impact && inReach) applyContact(12, false, {});
                } else {
                    rp.contactClip = 0;
                    rp.contactPhase = 0;
                    if (inReach && nowMs - rp.lastContactMs >= 550) {
                        rp.lastContactMs = nowMs;
                        applyContact(10, false, {});
                    }
                }
            } else {
                rp.contactClip = 0;
                rp.contactPhase = 0;
            }

            // Sync health, armour & death state
            bool invisNow = (rp.targetState.extraFlags & PEF_INVISIBLE) != 0;
            if (invisNow != rp.wasInvisible) {
                if (auto fnSetVis = ResolveNative(HASH_SET_CHAR_VISIBLE)) {
                    InvokeNativeVoid(fnSetVis, rp.nativeHandle, uint32_t(invisNow ? 0 : 1));
                }
                rp.wasInvisible = invisNow;
            }
            bool isDead = ((rp.targetState.moveFlags & PMF_DEAD) != 0) || (rp.targetState.health <= 0.0f);
            if (isDead != rp.wasDead) {
                rp.wasDead = isDead;
                if (isDead) {
                    if (fnSetInvinc) InvokeNativeVoid(fnSetInvinc, rp.nativeHandle, uint32_t(0));
                    if (fnSetHealth) InvokeNativeVoid(fnSetHealth, rp.nativeHandle, uint32_t(0));
                } else {
                    if (fnSetInvinc) InvokeNativeVoid(fnSetInvinc, rp.nativeHandle, uint32_t(1));
                    if (fnSetHealth) InvokeNativeVoid(fnSetHealth, rp.nativeHandle, static_cast<int>(rp.targetState.health));
                }
            } else if (!isDead && fnSetHealth) {
                InvokeNativeVoid(fnSetHealth, rp.nativeHandle, static_cast<int>(rp.targetState.health));
            }
            if (!isDead && fnGetArmour && fnAddArmour) {
                uint32_t curArmour = 0;
                InvokeNativeVoid(fnGetArmour, rp.nativeHandle, reinterpret_cast<uint32_t>(&curArmour));
                int targetArmour = static_cast<int>(rp.targetState.armor);
                int diff = targetArmour - static_cast<int>(curArmour);
                if (std::abs(diff) >= 5) {
                    InvokeNativeVoid(fnAddArmour, rp.nativeHandle, diff);
                }
            }

            // Sync weapon equip / unequip
            if (rp.targetState.weaponHash != rp.lastWeapon) {
                if (rp.targetState.weaponHash != 0 && fnGiveWeapon) {
                    uint32_t ammo = rp.targetState.weaponAmmo;
                    InvokeNativeVoid(fnGiveWeapon, rp.nativeHandle, rp.targetState.weaponHash, ammo, uint32_t(1));
                }
                if (fnSetWeapon) {
                    InvokeNativeVoid(fnSetWeapon, rp.nativeHandle, rp.targetState.weaponHash, uint32_t(1));
                }
                rp.lastWeapon = rp.targetState.weaponHash;
                rp.lastClipAmmo = 0xffff;
            }

            if (!isDead && rp.targetState.weaponHash && rp.lastAmmo != rp.targetState.weaponAmmo) {
                InvokeNativeVoid(fnSetAmmo, rp.nativeHandle, rp.targetState.weaponHash, rp.targetState.weaponAmmo);
                rp.lastAmmo = rp.targetState.weaponAmmo;
            }

            if (!isDead && rp.lastWeapon && rp.targetState.clipAmmo != 0xffff &&
                rp.targetState.clipAmmo <= rp.targetState.weaponAmmo && rp.lastClipAmmo != rp.targetState.clipAmmo) {
                InvokeNativeVoid(ResolveNative(0x6E1A0A84),rp.nativeHandle,rp.lastWeapon,uint32_t(rp.targetState.clipAmmo));
                rp.lastClipAmmo = rp.targetState.clipAmmo;
            }
            if (rp.targetState.appearance.hash != 0 && rp.targetState.appearance.hash != rp.lastAppearanceHash) {
                ApplyPedAppearance(*this, rp.nativeHandle, rp.targetState.appearance);
                rp.lastAppearanceHash = rp.targetState.appearance.hash;
            }
            bool reloadNow = (rp.targetState.moveFlags & PMF_RELOADING) != 0;
            if (reloadNow && !rp.wasReloading && !isDead && rp.targetState.weaponHash > 3 && nowMs >= rp.nextReloadAnimMs) {
                const char* rlGrp = (rp.targetState.weaponHash >= 12) ? "gun@rifle" :
                                    (rp.targetState.weaponHash >= 10) ? "gun@shotgun" : "gun@handgun";
                const char* rlClip = (rp.targetState.weaponHash >= 10) ? "p_load" : "reload";
                if (!InvokeNativeRet<int>(ResolveNative(0x1D3F681D), 0, rlGrp)) {
                    InvokeNativeVoid(ResolveNative(0x65F874DE), rlGrp);
                } else {
                    InvokeNativeVoid(ResolveNative(0x75533E74), rp.nativeHandle, rlClip, rlGrp, 8.0f, 0, 0);
                    rp.nextReloadAnimMs = nowMs + 900;
                }
            }
            rp.wasReloading = reloadNow;

            // Sync vehicle entry / passenger seat / exit (including drive-by shooting)
            g_syncPhase = "syncPedVehicle";
            bool inSyncedVehicle = false;
            if (rp.targetState.vehicleId != INVALID_ENTITY_ID) {
                auto vit = vehicles_.find(rp.targetState.vehicleId);
                if (vit != vehicles_.end() && vehExists(vit->second.nativeHandle)) {
                    inSyncedVehicle = true;
                    uint32_t vhHandle = vit->second.nativeHandle;
                    uint32_t seatOcc = 0;
                    if (rp.targetState.seatIndex <= 0) {
                        if (fnGetDriver) InvokeNativeVoid(fnGetDriver, vhHandle, reinterpret_cast<uint32_t>(&seatOcc));
                    } else {
                        auto fnSeatPed = ResolveNative(HASH_GET_CHAR_PASSENGER_SEAT);
                        if (fnSeatPed) InvokeNativeVoid(fnSeatPed, vhHandle, static_cast<uint32_t>(rp.targetState.seatIndex - 1), reinterpret_cast<uint32_t>(&seatOcc));
                    }
                    bool seatedInExactSeat = (seatOcc == rp.nativeHandle);
                    bool seatedInCar = seatedInExactSeat || (fnIsSittingInCar
                        ? (InvokeNativeRet<int>(fnIsSittingInCar, 0, rp.nativeHandle, vhHandle) != 0)
                        : (fnIsInCar && InvokeNativeRet<int>(fnIsInCar, 0, rp.nativeHandle, vhHandle) != 0));
                    bool seatChanged = (rp.lastVehicleId != rp.targetState.vehicleId || rp.lastSeatIndex != rp.targetState.seatIndex);
                    if (auto fnNoDrag = ResolveNative(HASH_SET_CHAR_CANT_DRAG_OUT)) {
                        InvokeNativeVoid(fnNoDrag, rp.nativeHandle, uint32_t(1));
                    }
                    rp.exitHoldUntilMs = 0;
                    bool targetInVeh = (rp.targetState.moveFlags & PMF_IN_VEHICLE) != 0;
                    bool targetEntering = (rp.targetState.moveFlags & PMF_ENTERING_VEH) != 0;
                    bool isGettingInNow = (fnGettingInCar && InvokeNativeRet<int>(fnGettingInCar, 0, rp.nativeHandle) != 0);
                    if (targetEntering && !targetInVeh) {
                        if (isGettingInNow) rp.enteringHoldUntilMs = nowMs + 600;
                        inSyncedVehicle = isGettingInNow || (nowMs < rp.enteringHoldUntilMs);
                    }
                    if (!seatedInExactSeat && (seatChanged || nowMs >= rp.nextSeatTryMs)) {
                        bool isGettingIn = isGettingInNow;
                        if (rp.targetState.seatIndex <= 0 && fnWarpCar) {
                            float x = 0, y = 0, z = 0;
                            if (fnGetCoords) InvokeNativeVoid(fnGetCoords, rp.nativeHandle, &x, &y, &z);
                            Vec3 offset = vit->second.targetState.position - Vec3{x,y,z};
                            auto enterDriver = ResolveNative(0x5BF03315);
                            if (isGettingIn) {
                                rp.nextSeatTryMs = nowMs + 450;
                                rp.enteringHoldUntilMs = nowMs + 600;
                                inSyncedVehicle = true;
                            } else if ((seatChanged || targetEntering) && enterDriver && offset.LengthSq() < 64.f &&
                                       vit->second.targetState.velocity.LengthSq() < 6.25f) {
                                rp.nextSeatTryMs = nowMs + 3400;
                                rp.enteringHoldUntilMs = nowMs + 3400;
                                rp.drive = {};
                                if (fnClearTasks) InvokeNativeVoid(fnClearTasks, rp.nativeHandle);
                                rp.wasMoving = false;
                                InvokeNativeVoid(enterDriver, rp.nativeHandle, vhHandle, uint32_t(8000));
                                inSyncedVehicle = true;
                            } else if (targetInVeh) {
                                rp.nextSeatTryMs = nowMs + 450;
                                rp.drive = {};
                                if (fnClearTasks) InvokeNativeVoid(fnClearTasks, rp.nativeHandle);
                                rp.wasMoving = false;
                                InvokeNativeVoid(fnWarpCar, rp.nativeHandle, vhHandle);
                            }
                        } else if (rp.targetState.seatIndex > 0) {
                            uint32_t maxPass = 3;
                            if (fnGetMaxPassengers) InvokeNativeVoid(fnGetMaxPassengers, vhHandle, reinterpret_cast<uint32_t>(&maxPass));
                            uint32_t passSeat = static_cast<uint32_t>(rp.targetState.seatIndex - 1);
                            if (passSeat < maxPass) {
                                float pedX = 0, pedY = 0, pedZ = 0;
                                if (fnGetCoords) InvokeNativeVoid(fnGetCoords, rp.nativeHandle, reinterpret_cast<uint32_t>(&pedX), reinterpret_cast<uint32_t>(&pedY), reinterpret_cast<uint32_t>(&pedZ));
                                float dx = vit->second.targetState.position.x - pedX;
                                float dy = vit->second.targetState.position.y - pedY;
                                float dist = std::sqrt(dx * dx + dy * dy);
                                auto fnTaskPass = ResolveNative(HASH_TASK_ENTER_CAR_PASS);
                                if (isGettingIn) {
                                    rp.nextSeatTryMs = nowMs + 450;
                                    rp.enteringHoldUntilMs = nowMs + 600;
                                    inSyncedVehicle = true;
                                } else if (!seatedInCar && (seatChanged || targetEntering) && dist < 8.0f && vit->second.targetState.velocity.Length() < 2.5f && fnTaskPass) {
                                    rp.nextSeatTryMs = nowMs + 3400;
                                    rp.enteringHoldUntilMs = nowMs + 3400;
                                    rp.drive = {};
                                    if (fnClearTasks) InvokeNativeVoid(fnClearTasks, rp.nativeHandle);
                                    rp.wasMoving = false;
                                    InvokeNativeVoid(fnTaskPass, rp.nativeHandle, vhHandle, uint32_t(8000), passSeat);
                                    inSyncedVehicle = true;
                                } else if (targetInVeh && fnWarpPassenger) {
                                    rp.nextSeatTryMs = nowMs + 450;
                                    rp.drive = {};
                                    if (fnClearTasks) InvokeNativeVoid(fnClearTasks, rp.nativeHandle);
                                    rp.wasMoving = false;
                                    InvokeNativeVoid(fnWarpPassenger, rp.nativeHandle, vhHandle, passSeat);
                                } else {
                                    rp.nextSeatTryMs = nowMs + 450;
                                }
                            }
                        }
                        rp.lastVehicleId = rp.targetState.vehicleId;
                        rp.lastSeatIndex = rp.targetState.seatIndex;
                    }
                }
            } else {
                rp.enteringHoldUntilMs = 0;
                bool stillInCar = (fnIsInAnyCar && InvokeNativeRet<int>(fnIsInAnyCar, 0, rp.nativeHandle) != 0);
                if (rp.lastVehicleId != INVALID_ENTITY_ID || stillInCar) {
                    if (stillInCar) {
                        if (rp.exitHoldUntilMs == 0) {
                            rp.exitHoldUntilMs = nowMs + 2000;
                            if (auto fnLeave = ResolveNative(0x1114089D)) {
                                InvokeNativeVoid(fnLeave, rp.nativeHandle);
                            }
                        }
                        if (nowMs < rp.exitHoldUntilMs) {
                            inSyncedVehicle = true;
                        } else {
                            if (fnClearTasks) InvokeNativeVoid(fnClearTasks, rp.nativeHandle);
                            if (fnWarpFromCar) InvokeNativeVoid(fnWarpFromCar, rp.nativeHandle, rp.targetState.position.x, rp.targetState.position.y, groundZ);
                            rp.exitHoldUntilMs = 0;
                            rp.lastVehicleId = INVALID_ENTITY_ID;
                            rp.lastSeatIndex = -1;
                        }
                    } else {
                        rp.exitHoldUntilMs = 0;
                        rp.lastVehicleId = INVALID_ENTITY_ID;
                        rp.lastSeatIndex = -1;
                    }
                }
            }

            g_syncPhase = "syncPedOnFoot";
            bool movingAim = false;
            if (!inSyncedVehicle && !isDead) {
                float curX = 0, curY = 0, curZ = 0;
                if (fnGetCoords) {
                    InvokeNativeVoid(fnGetCoords, rp.nativeHandle, reinterpret_cast<uint32_t>(&curX), reinterpret_cast<uint32_t>(&curY), reinterpret_cast<uint32_t>(&curZ));
                }
                float dx = rp.targetState.position.x - curX;
                float dy = rp.targetState.position.y - curY;
                float dz = rp.targetState.position.z - curZ;
                float dist = std::sqrt(dx * dx + dy * dy + dz * dz);

                // The victim simulates the collision. Keep locomotion and hard position
                // corrections off the replica while Euphoria owns its body and get-up.
                bool ragdoll = (rp.targetState.moveFlags & PMF_RAGDOLL) != 0;
                bool physical = InvokeNativeRet<int>(ResolveNative(0x3E251ADE), 0, rp.nativeHandle) != 0;
                if (ragdoll) {
                    if (!rp.wasRagdoll) {
                        rp.wasRagdoll = true;
                        rp.wasMoving = false;
                        rp.drive = {};
                        rp.activeClip = 0;
                    }
                    if (nowMs >= rp.nextRagdollMs) {
                        if (!physical) {
                            InvokeNativeVoid(ResolveNative(0x1A0F56C5), rp.nativeHandle, 100, 750, 0, 1, 1, 0);
                        }
                        if (!physical || dist > .32f) {
                            const auto& v = rp.targetState.velocity;
                            float gain = std::min(3.f, 4.f / std::max(dist, .01f));
                            InvokeNativeVoid(fnSetCharVel, rp.nativeHandle,
                                v.x + gain * dx, v.y + gain * dy, v.z + gain * dz);
                        }
                        rp.nextRagdollMs = nowMs + 90;
                    }
                    ++it;
                    continue;
                }
                if (rp.wasRagdoll) {
                    rp.wasRagdoll = false;
                    rp.nextRagdollMs = 0;
                    rp.ragdollEndedMs = nowMs;
                    if (physical) InvokeNativeVoid(ResolveNative(0x762301C8), rp.nativeHandle, 1);
                }
                bool isGettingUpNow = fnIsGettingUp &&
                    InvokeNativeRet<int>(fnIsGettingUp, 0, rp.nativeHandle) != 0;
                if (physical || isGettingUpNow || (rp.ragdollEndedMs && nowMs - rp.ragdollEndedMs < 250)) {
                    ++it;
                    continue;
                }
                rp.ragdollEndedMs = 0;
                auto command = rp.drive.Update(rp.targetState, {curX,curY,curZ}, nowMs);
                ++deviations_;
                deviationSum_ += dist;
                hardSnaps_ += command.snap;
                if (command.snap) {
                    // No-offset coordinates already use the same origin as GET_CHAR_COORDINATES.
                    if (fnSetCharCoordsNoOff) InvokeNativeVoid(fnSetCharCoordsNoOff, rp.nativeHandle,
                        rp.targetState.position.x, rp.targetState.position.y, rp.targetState.position.z);
                    else InvokeNativeVoid(fnSetCharCoords, rp.nativeHandle,
                        rp.targetState.position.x, rp.targetState.position.y, groundZ);
                }
                auto fnPedInAir = ResolveNative(HASH_IS_CHAR_IN_AIR);
                bool pedInAirNow = (fnPedInAir && InvokeNativeRet<int>(fnPedInAir, 0, rp.nativeHandle) != 0);
                auto fnPedPlayingAnim = ResolveNative(0x673E4CD2);
                bool pedJumpAnimNow = false;
                if (fnPedPlayingAnim) {
                    const char* rjGrp = rp.targetState.weaponHash >= 10 ? "jump_rifle" : "jump_std";
                    pedJumpAnimNow =
                        InvokeNativeRet<int>(fnPedPlayingAnim, 0, rp.nativeHandle, rjGrp, "jump_on_spot") != 0 ||
                        InvokeNativeRet<int>(fnPedPlayingAnim, 0, rp.nativeHandle, rjGrp, "jump_takeoff_l") != 0 ||
                        InvokeNativeRet<int>(fnPedPlayingAnim, 0, rp.nativeHandle, rjGrp, "jump_takeoff_r") != 0 ||
                        InvokeNativeRet<int>(fnPedPlayingAnim, 0, rp.nativeHandle, rjGrp, "jump_launch_l") != 0 ||
                        InvokeNativeRet<int>(fnPedPlayingAnim, 0, rp.nativeHandle, rjGrp, "jump_launch_r") != 0;
                }
                if (command.jump && fnTaskJump && !pedInAirNow && !pedJumpAnimNow && nowMs >= rp.nextJumpTryMs) {
                    float horizSpeed = std::hypot(rp.targetState.velocity.x, rp.targetState.velocity.y);
                    bool runningJump = horizSpeed > 1.25f ||
                                       (rp.targetState.moveFlags & (PMF_RUNNING | PMF_SPRINTING)) != 0;
                    if ((!runningJump || rp.wasMoving) && fnClearTasks) {
                        InvokeNativeVoid(fnClearTasks, rp.nativeHandle);
                    }
                    InvokeNativeVoid(fnTaskJump, rp.nativeHandle, uint32_t(runningJump ? 1 : 0));
                    rp.nextJumpTryMs = nowMs + 950;
                    rp.wasMoving = false;
                    rp.standingJumpStartedMs = runningJump ? 0 : nowMs;
                    rp.standingJumpPlayedFallback = false;
                }
                if (rp.standingJumpStartedMs && !rp.standingJumpPlayedFallback &&
                    nowMs - rp.standingJumpStartedMs >= 50 && nowMs - rp.standingJumpStartedMs < 240 &&
                    !pedInAirNow && !pedJumpAnimNow) {
                    const char* rjGrp = rp.targetState.weaponHash >= 10 ? "jump_rifle" : "jump_std";
                    if (!InvokeNativeRet<int>(ResolveNative(0x1D3F681D), 0, rjGrp)) {
                        InvokeNativeVoid(ResolveNative(0x65F874DE), rjGrp);
                    } else {
                        InvokeNativeVoid(ResolveNative(0x75533E74), rp.nativeHandle, "jump_on_spot", rjGrp, 8.0f, 0, 0);
                        rp.standingJumpPlayedFallback = true;
                    }
                } else if (pedInAirNow || pedJumpAnimNow ||
                           (rp.standingJumpStartedMs && nowMs - rp.standingJumpStartedMs >= 240)) {
                    rp.standingJumpStartedMs = 0;
                }
                bool crouch = (rp.targetState.moveFlags & PMF_CROUCHING) != 0;
                if (crouch != rp.wasCrouching) {
                    rp.wasCrouching = crouch;
                    InvokeNativeVoid(fnSetDuck ? fnSetDuck : fnToggleDuck, rp.nativeHandle, uint32_t(crouch));
                }
                auto clip = FindClip(rp.targetState);
                const auto& target = rp.targetState;
                float clipBlend = target.animBlendIn > 0.1f ? target.animBlendIn : 8.0f;
                ScriptClip scripted{target.scriptGroup.c_str(), target.scriptAnim.c_str(), clipBlend};
                if (!clip && !target.scriptAnim.empty() && scripted.groupKey == target.animGroupHash &&
                    scripted.nameKey == target.animNameHash) clip = &scripted;
                bool strike = clip && IsStrike(rp.targetState);
                bool isUpperLayer = clip && ((target.animFlags & PAF_UPPER_BODY) != 0);
                if (ragdoll || command.airborne || (rp.targetState.moveFlags & PMF_SWIMMING) ||
                    (!strike && !isUpperLayer && (rp.targetState.moveFlags & (PMF_MELEE | PMF_AIMING | PMF_FIRING)))) clip = nullptr;
                if (clip && (rp.activeClip != clip->nameKey ||
                    (strike && rp.lastStrikePhase > rp.targetState.animPhase + 18000))) {
                    rp.nextClipMs = 0;
                    rp.activeClip = 0;
                }
                if (strike) rp.lastStrikePhase = rp.targetState.animPhase;
                if (!clip && rp.activeClip) {
                    if (!ragdoll && !command.airborne) {
                        if (fnClearSecTask) InvokeNativeVoid(fnClearSecTask, rp.nativeHandle);
                        if (fnClearTasks && !isUpperLayer) InvokeNativeVoid(fnClearTasks, rp.nativeHandle);
                    }
                    rp.strikeStartedMs = 0;
                    rp.drive.refresh = 0;
                    rp.activeClip = 0;
                    rp.nextClipMs = 0;
                }
                if (clip && nowMs >= rp.nextClipMs) {
                    rp.nextClipMs = nowMs + (strike ? 45 : 150);
                    auto ped = rp.nativeHandle;
                    if (!InvokeNativeRet<int>(ResolveNative(0x1D3F681D),0,clip->group)) {
                        InvokeNativeVoid(ResolveNative(0x65F874DE),clip->group);
                    } else if (!InvokeNativeRet<int>(ResolveNative(0x673E4CD2),0,ped,clip->group,clip->name)) {
                        if (rp.activeClip != clip->nameKey || (!strike && rp.targetState.animPhase < 59000)) {
                            uint32_t loopBit = (target.animFlags & PAF_LOOP) ? 1u : 0u;
                            uint32_t holdBit = (target.animFlags & PAF_HOLD_LAST) ? 1u : 0u;
                            if (isUpperLayer) {
                                // Blend upper-body/secondary task cleanly (TaskPlayAnimSecondaryUpperBody 0x34574B2A)
                                // so walking/running continues on lower body while drinking, calling, cuffing, or pointing.
                                auto fnUpper = ResolveNative(0x34574B2A);
                                if (fnUpper) {
                                    InvokeNativeVoid(fnUpper, ped, clip->name, clip->group, clipBlend,
                                                     uint32_t(0), uint32_t(0), loopBit, holdBit, int32_t(-1));
                                } else {
                                    InvokeNativeVoid(ResolveNative(0x75533E74), ped, clip->name, clip->group,
                                                     clipBlend, uint32_t(0), uint32_t(0x20));
                                }
                            } else if (target.animStartPhase > 0.01f && target.animStartPhase < 0.99f && ResolveNative(0x1A122D03)) {
                                InvokeNativeVoid(ResolveNative(0x1A122D03), ped, clip->name, clip->group,
                                                 clipBlend, uint32_t(0), uint32_t(0), target.animStartPhase);
                            } else {
                                InvokeNativeVoid(ResolveNative(0x75533E74), ped, clip->name, clip->group,
                                                 clipBlend, uint32_t(0), uint32_t(0));
                            }
                            if (target.animSpeed > 0.05f && std::abs(target.animSpeed - 1.0f) > 0.05f) {
                                // SET_CHAR_ANIM_SPEED (0x759F36AD -> fallback no-op if unavailable)
                                if (auto fnSpd = ResolveNative(0x759F36AD)) {
                                    InvokeNativeVoid(fnSpd, ped, clip->group, clip->name, target.animSpeed);
                                }
                            }
                            rp.activeClip = clip->nameKey;
                            rp.strikeStartedMs = strike ? nowMs : 0;
                            rp.nextClipMs = nowMs + (strike ? 60 : 250);
                        }
                    } else {
                        float phase = 0, wanted = rp.targetState.animPhase/65535.f;
                        if (InvokeNativeVoid(ResolveNative(0x555D3B8C),ped,clip->group,clip->name,&phase)
                            && std::abs(phase-wanted) > .12f)
                            InvokeNativeVoid(ResolveNative(0x245F424F),ped,clip->group,clip->name,wanted);
                    }
                }
                bool meleeNow = (rp.targetState.moveFlags & PMF_MELEE) != 0;
                bool meleeEdge = meleeNow && !rp.wasMeleeActive;
                rp.wasMeleeActive = meleeNow;
                if (meleeEdge) rp.pendingMeleeUntilMs = nowMs + 320;
                if (clip || ragdoll || command.airborne || rp.targetState.weaponHash > 3)
                    rp.pendingMeleeUntilMs = 0;
                if (nowMs < rp.pendingMeleeUntilMs && nowMs >= rp.nextMeleeFallbackMs) {
                    const char* mGrp = rp.targetState.weaponHash == 3 ? "melee_knife_core" :
                                       rp.targetState.weaponHash > 0 ? "melee_baseball_core" : "melee_player_unarmed";
                    if (!InvokeNativeRet<int>(ResolveNative(0x1D3F681D), 0, mGrp)) {
                        InvokeNativeVoid(ResolveNative(0x65F874DE), mGrp);
                    } else {
                        rp.pendingMeleeUntilMs = 0;
                        rp.meleeToggle = !rp.meleeToggle;
                        const char* mName = rp.targetState.weaponHash == 3
                                            ? (rp.meleeToggle ? "med_swipe_start_a" : "med_swipe_start_b")
                                            : (rp.meleeToggle ? "hook_l" : "hook_r");
                        InvokeNativeVoid(ResolveNative(0x75533E74), rp.nativeHandle, mName, mGrp, 8.0f, 0, 0);
                        rp.nextMeleeFallbackMs = nowMs + 320;
                    }
                }
                bool meleePlaying = (nowMs < rp.nextMeleeFallbackMs);
                bool jumpStarting = rp.drive.lastJump && nowMs - rp.drive.lastJump < 240;
                bool senderIdle = !jumpStarting && !clip && !meleePlaying && !ragdoll && !isGettingUpNow &&
                                  !command.jump && !command.airborne && !pedInAirNow && !pedJumpAnimNow &&
                                  MovementPhase(rp.targetState) == Phase::Idle &&
                                  !(rp.targetState.moveFlags & (PMF_AIMING | PMF_MELEE | PMF_FIRING |
                                                                PMF_SWIMMING | PMF_CROUCHING | PMF_ENTERING_VEH));
                float remoteSpeed = 0.0f;
                if (senderIdle && fnGetCharSpeed) {
                    InvokeNativeVoid(fnGetCharSpeed, rp.nativeHandle, reinterpret_cast<uint32_t>(&remoteSpeed));
                }
                float curH = rp.targetState.heading;
                if (fnGetPedHeading) {
                    InvokeNativeVoid(fnGetPedHeading, rp.nativeHandle, &curH);
                }
                float hDelta = std::remainder(rp.targetState.heading - curH, 360.0f);
                float hDiff = std::abs(hDelta);
                bool turningInPlace = senderIdle && !command.stop && !rp.wasMoving &&
                                      ((rp.wasTurning && hDiff > 6.0f) || hDiff > 10.0f);
                auto aimWalk = ResolveNative(0x2A2959DA);
                const bool aimingNow = (rp.targetState.moveFlags & PMF_AIMING) != 0;
                const bool aimFists = aimingNow && (rp.targetState.weaponHash == 0);
                movingAim = aimWalk && command.mode && aimingNow && !clip && !meleePlaying &&
                    !jumpStarting && !pedInAirNow && !pedJumpAnimNow;
                if (movingAim) {
                    if (command.move || nowMs >= rp.nextAimMs) {
                        const auto& d = command.destination;
                        const auto& t = rp.targetState.aimTarget;
                        InvokeNativeVoid(aimWalk, rp.nativeHandle, d.x, d.y, groundZ, command.mode,
                                         .25f, .5f, uint32_t(0), t.x, t.y, t.z, uint32_t(0));
                        rp.nextAimMs = nowMs + 180;
                    }
                } else if (!jumpStarting && !isGettingUpNow && !clip && !meleePlaying && !command.jump && !command.airborne && !pedInAirNow && !pedJumpAnimNow &&
                    !ragdoll && command.move && fnGoStraight) {
                    rp.wasTurning = false;
                    InvokeNativeVoid(fnGoStraight,rp.nativeHandle,command.destination.x,command.destination.y,
                                     groundZ,command.mode,uint32_t(900));
                } else if (senderIdle && !turningInPlace &&
                           (command.stop || rp.wasMoving || remoteSpeed > 0.16f)) {
                    if (fnClearTasks) InvokeNativeVoid(fnClearTasks, rp.nativeHandle);
                    if (fnClearSecTask) InvokeNativeVoid(fnClearSecTask, rp.nativeHandle);
                    rp.nextIdleClearMs = nowMs + 160;
                }
                if (aimFists && !ragdoll && !clip) {
                    const float adx = rp.targetState.aimTarget.x - curX;
                    const float ady = rp.targetState.aimTarget.y - curY;
                    if (adx * adx + ady * ady > 0.25f) {
                        const float aimYaw = std::fmod(std::atan2(-adx, ady) * 57.2957795f + 360.0f, 360.0f);
                        hDelta = std::remainder(aimYaw - curH, 360.0f);
                        hDiff = std::abs(hDelta);
                    }
                }
                if (!clip && std::abs(command.playback - rp.playback) > .045f) {
                    InvokeNativeVoid(fnMoveSpeed,rp.nativeHandle,command.playback);
                    rp.playback = command.playback;
                }
                rp.wasMoving = !command.jump && !command.airborne && !pedInAirNow && !pedJumpAnimNow && !ragdoll && command.mode != 0;
                // Preserve the engine's foot placement and jump impulse; only correct velocity on drift or airborne arcs.
                // Never inject horizontal SET_CHAR_VELOCITY when the sender is Idle, or Euphoria plays phantom walk steps.
                bool jumpLaunching = command.jump || (pedJumpAnimNow && !pedInAirNow) ||
                                     (rp.drive.lastJump > 0 && nowMs - rp.drive.lastJump < 240 && command.velocity.z <= 0.25f);
                if (senderIdle) {
                    if (command.stop || (!turningInPlace && remoteSpeed > 0.16f)) {
                        InvokeNativeVoid(fnSetCharVel, rp.nativeHandle, 0.0f, 0.0f, std::min(0.0f, command.velocity.z));
                    }
                    if (!command.snap && dist > 0.16f && dist < 5.0f && fnSetCharCoordsNoOff) {
                        float blendX = curX + dx * 0.22f;
                        float blendY = curY + dy * 0.22f;
                        float blendZ = curZ + dz * 0.22f;
                        InvokeNativeVoid(fnSetCharCoordsNoOff, rp.nativeHandle, blendX, blendY, blendZ);
                    }
                } else if (!ragdoll && !jumpLaunching && (command.airborne || command.snap || command.stop ||
                    dist > (rp.wasMoving ? .35f : .08f))) {
                    auto v = command.velocity;
                    InvokeNativeVoid(fnSetCharVel,rp.nativeHandle,v.x,v.y,v.z);
                }
                if (!ragdoll) {
                    if (fnSetDesiredHeading) {
                        InvokeNativeVoid(fnSetDesiredHeading, rp.nativeHandle, rp.targetState.heading);
                    }
                    bool canTurnTask = senderIdle && !command.stop && !rp.wasMoving && fnTaskAchieveHeading != nullptr;
                    if (canTurnTask && hDiff > 10.0f) {
                        float turnGoalDiff = std::abs(std::remainder(rp.targetState.heading - rp.turnTargetHeading, 360.0f));
                        if (!rp.wasTurning || (turnGoalDiff > 14.0f && nowMs >= rp.nextTurnTaskMs) ||
                            nowMs >= rp.nextTurnTaskMs + 600) {
                            InvokeNativeVoid(fnTaskAchieveHeading, rp.nativeHandle, rp.targetState.heading);
                            rp.wasTurning = true;
                            rp.turnTargetHeading = rp.targetState.heading;
                            rp.nextTurnTaskMs = nowMs + 320;
                        }
                    } else {
                        if (rp.wasTurning && (!canTurnTask || hDiff <= 6.0f)) {
                            rp.wasTurning = false;
                        }
                        if (hDiff > 2.5f && fnSetCharHeading) {
                            const bool aimingLock = (rp.targetState.moveFlags & PMF_AIMING) != 0;
                            float maxStep = aimingLock ? 18.0f
                                          : (rp.wasMoving ? 10.0f : (clip ? 14.0f : 6.0f));
                            float step = std::clamp(hDelta * 0.35f, -maxStep, maxStep);
                            float smoothH = std::fmod(curH + step + 360.0f, 360.0f);
                            InvokeNativeVoid(fnSetCharHeading, rp.nativeHandle, smoothH);
                        }
                    }
                } else {
                    rp.wasTurning = false;
                }
            }
            // A reliable shot is the sole firing trigger. Snapshot flags never
            // create a second bullet or start an autonomous combat task.
            if (!isDead) {
                auto shot = std::find_if(pendingShots_.begin(),pendingShots_.end(),[&](const auto& s) {
                    return s.shooter == it->first && s.weaponHash == rp.targetState.weaponHash;
                });
                if (shot != pendingShots_.end()) {
                    const auto& t = shot->target;
                    InvokeNativeVoid(fnShootCoord,rp.nativeHandle,t.x,t.y,t.z,uint32_t(90),uint32_t(1));
                    rp.nextAimMs = nowMs + 100;
                    pendingShots_.erase(shot);
                } else if (!movingAim && (rp.targetState.moveFlags & PMF_AIMING) && rp.targetState.weaponHash &&
                           !(rp.targetState.moveFlags & (PMF_RAGDOLL | PMF_MELEE | PMF_JUMPING | PMF_FALLING)) &&
                           nowMs >= rp.nextAimMs) {
                    const auto& t = rp.targetState.aimTarget;
                    InvokeNativeVoid(fnAimCoord,rp.nativeHandle,t.x,t.y,t.z,uint32_t(320));
                    rp.nextAimMs = nowMs + 220;
                }
            } else rp.drive = {};
        }
        ++it;
    }

    // Publish outbound snapshot buffers & remote metadata with <1us lock hold.
    {
        std::lock_guard<std::mutex> olk(outMutex_);
        if (hasCachedLocalState_) {
            outLocalState_ = cachedLocalState_;
            outHasLocalState_ = true;
        }
        if (hasCachedLocalVehState_) {
            outLocalVehState_ = cachedLocalVehState_;
            outHasLocalVehState_ = true;
        } else {
            outHasLocalVehState_ = false;
        }
        if (hasPendingVehCreate_) {
            outVehCreate_ = pendingVehCreate_;
            outVehLocalHandle_ = pendingVehLocalHandle_;
            outHasVehCreate_ = true;
            hasPendingVehCreate_ = false;
        }
        while (!localShots_.empty()) {
            outShots_.push_back(localShots_.front());
            localShots_.pop_front();
        }
        while (!localImpacts_.empty()) {
            outImpacts_.push_back(localImpacts_.front());
            localImpacts_.pop_front();
        }
        while (!localExplosions_.empty()) {
            outExplosions_.push_back(localExplosions_.front());
            localExplosions_.pop_front();
        }
        while (!localVehDamages_.empty()) {
            outVehDamages_.push_back(localVehDamages_.front());
            localVehDamages_.pop_front();
        }
    }
    if (metaDirty) {
        std::lock_guard<std::mutex> mlk(uiMutex_);
        remoteMeta_.clear();
        for (const auto& [pid, rp] : remotePeds_) {
            if (!rp.pendingDelete) {
                remoteMeta_[pid] = {rp.nativeHandle, rp.name};
            }
        }
    }

    g_syncPhase = "idle";
    static uint64_t s_lastSyncSummaryMs = 0;
    uint64_t syncNowMs = UdpSocket::NowMs();
    if (syncNowMs - s_lastSyncSummaryMs >= 5000) {
        s_lastSyncSummaryMs = syncNowMs;
        size_t spawnedCount = 0;
        for (const auto& [pid, rp] : remotePeds_) {
            if (rp.nativeHandle != 0) ++spawnedCount;
        }
        char buf[192];
        std::snprintf(buf, sizeof(buf),
                      "[Sync] localReady=%d pos=(%.1f,%.1f,%.1f) remotePeds=%zu (spawned=%zu) vehicles=%zu",
                      hasCachedLocalState_ ? 1 : 0,
                      cachedLocalState_.position.x, cachedLocalState_.position.y, cachedLocalState_.position.z,
                      remotePeds_.size(), spawnedCount, vehicles_.size());
        AdapterLog(buf);
    }
}

static void LogSyncException(DWORD exCode, void* exAddr) {
    static DWORD s_lastLoggedEx = 0;
    static const char* s_lastPhase = nullptr;
    if (s_lastLoggedEx != exCode || s_lastPhase != g_syncPhase) {
        s_lastLoggedEx = exCode;
        s_lastPhase = g_syncPhase;
        char buf[192];
        std::snprintf(buf, sizeof(buf),
                      "[Sync] SEH exception 0x%08lX caught at 0x%08X (phase=%s) inside SyncRemoteEntitiesOnGameThread",
                      exCode, static_cast<unsigned int>(reinterpret_cast<uintptr_t>(exAddr)),
                      g_syncPhase ? g_syncPhase : "unknown");
        AdapterLog(buf);
    }
}

static void SafeSyncCallInner(GTAIVAdapter* self, DWORD& exCode, void*& exAddr) {
    __try {
        self->SyncRemoteEntitiesOnGameThread();
    } __except (exCode = GetExceptionCode(),
                exAddr = GetExceptionInformation()->ExceptionRecord->ExceptionAddress,
                EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void SafeSyncCall(GTAIVAdapter* self) {
    DWORD exCode = 0;
    void* exAddr = nullptr;
    ++g_sehGuardDepth;
    SafeSyncCallInner(self, exCode, exAddr);
    --g_sehGuardDepth;
    if (exCode != 0) {
        LogSyncException(exCode, exAddr);
    }
}

static void SafeGameCbCallInner(const std::function<void()>& cb, DWORD& exCode, void*& exAddr) {
    __try {
        cb();
    } __except (exCode = GetExceptionCode(),
                exAddr = GetExceptionInformation()->ExceptionRecord->ExceptionAddress,
                EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void SafeGameCbCall(const std::function<void()>& cb) {
    DWORD exCode = 0;
    void* exAddr = nullptr;
    ++g_sehGuardDepth;
    SafeGameCbCallInner(cb, exCode, exAddr);
    --g_sehGuardDepth;
    if (exCode != 0) {
        LogSyncException(exCode, exAddr);
    }
}

void GTAIVAdapter::OnGameTick() {
    // During window or device transitions GTA can pump messages from inside
    // a native. A nested script callback must not enter the same Lua VM/lock.
    static thread_local bool ticking = false;
    if (ticking) return;
    struct TickGuard { bool& flag; ~TickGuard() { flag=false; } } guard{ticking};
    ticking = true;
    if (g_gtaBase) {
        *reinterpret_cast<volatile uint8_t*>(g_gtaBase + 0xB279F8) = 0; // CTimer::m_UserPause = 0
        bool natMenu = (*reinterpret_cast<const volatile uint8_t*>(g_gtaBase + 0xCC7F6F) != 0);
        if (natMenu != menuOpen_) {
            menuOpen_ = natMenu;
        }
        if (natMenu) {
            uint32_t pageId = *reinterpret_cast<const volatile uint32_t*>(g_gtaBase + 0xCC7854);
            if (pageId == 0x31 || pageId == 0x3E) { // Map page: keep native opaque 2D map rendering
                *reinterpret_cast<volatile uint8_t*>(g_gtaBase + 0xB0C00F) = 0xFF;
                *reinterpret_cast<volatile uint8_t*>(g_gtaBase + 0xDDE46E) = 0xFF;
            } else { // Non-Map menu pages (Pause / Settings / Audio / Display / Controls)
                *reinterpret_cast<volatile uint8_t*>(g_gtaBase + 0xB0C00F) = 0x48;
                auto* sprAlpha = reinterpret_cast<volatile uint8_t*>(g_gtaBase + 0xDDE46E);
                if (*sprAlpha > 0x48) *sprAlpha = 0x48;
            }
        }
    }
    static bool s_loggedFirst = false;
    if (!s_loggedFirst) {
        s_loggedFirst = true;
        AdapterLog("[Adapter] First OnGameTick enter");
    }
    FlushVirtualRedirectLogs();
    std::function<void()> gameCb;
    {
        auto started=std::chrono::steady_clock::now();
        SafeSyncCall(this);
        auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-started).count();
        ++frames_;
        syncUs_+=us;
        worstUs_=std::max(worstUs_,us);
        auto now=UdpSocket::NowMs();
        if (!metricStart_) metricStart_=now;
        if (now-metricStart_ >= 5000) {
            char buf[256];
            std::snprintf(buf,sizeof(buf),
                "[GameSync] frames=%llu meanUs=%.1f maxUs=%.1f observations=%llu meanOffset=%.3f hardSnaps=%llu",
                frames_,syncUs_/frames_,worstUs_,deviations_,deviations_ ? deviationSum_/deviations_ : 0.,hardSnaps_);
            AdapterLog(buf);
            metricStart_=now;
            frames_=deviations_=hardSnaps_=0;
            syncUs_=worstUs_=deviationSum_=0;
        }
        std::lock_guard<std::mutex> ulk(uiMutex_);
        gameCb = onGameTick_;
    }
    if (gameCb) {
        auto start = std::chrono::steady_clock::now();
        SafeGameCbCall(gameCb);
        double ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        static uint64_t lastHitch = 0;
        if (ms >= 16.7 && UdpSocket::NowMs()-lastHitch >= 500) {
            lastHitch = UdpSocket::NowMs();
            AdapterLog("[Perf] game-thread resource callback took " + std::to_string(ms) + " ms");
        }
    }
    {
        bool needCam = false;
        std::vector<DuiVehAttach> attachesCopy;
        uint64_t nowMsDui = UdpSocket::NowMs();
        {
            std::lock_guard<std::mutex> lock(uiMutex_);
            for (auto it = duiDraws_.begin(); it != duiDraws_.end();) {
                if (nowMsDui > it->second.untilMs) it = duiDraws_.erase(it);
                else ++it;
            }
            needCam = !duiDraws_.empty() || !duiVehAttachments_.empty();
            for (const auto& [did, att] : duiVehAttachments_) attachesCopy.push_back(att);
        }
        for (const auto& att : attachesCopy) {
            auto fnExists = ResolveNative(HASH_DOES_VEHICLE_EXIST);
            auto fnCoords = ResolveNative(HASH_GET_CAR_COORDINATES);
            auto fnHdg = ResolveNative(HASH_GET_CAR_HEADING);
            if (!fnExists || !fnCoords || !InvokeNativeRet<int>(fnExists, 0, att.carHandle)) continue;
            float vx = 0, vy = 0, vz = 0, vh = 0, vp = 0, vr = 0;
            InvokeNativeVoid(fnCoords, att.carHandle, &vx, &vy, &vz);
            if (fnHdg) InvokeNativeVoid(fnHdg, att.carHandle, &vh);
            if (auto fnP = ResolveNative(HASH_GET_CAR_PITCH)) InvokeNativeVoid(fnP, att.carHandle, &vp);
            if (auto fnR = ResolveNative(HASH_GET_CAR_ROLL)) InvokeNativeVoid(fnR, att.carHandle, &vr);
            constexpr float kD2R = 0.01745329252f;
            float yRad = vh * kD2R;
            float cy = std::cos(yRad), sy = std::sin(yRad);
            // Local vehicle axes: +Y forward, +X right, +Z up
            Vec3 worldPos{
                vx + att.offset.x * cy - att.offset.y * sy,
                vy + att.offset.x * sy + att.offset.y * cy,
                vz + att.offset.z
            };
            Vec3 worldRot{vp + att.rotDeg.x, vr + att.rotDeg.y, vh + att.rotDeg.z};
            SubmitDui3D(att.duiId, worldPos, att.w, att.h, worldRot, att.alpha);
            needCam = true;
        }
        if (needCam) {
            uint32_t cam = 0;
            if (auto fnCam = ResolveNative(0x0B2A2801)) InvokeNativeVoid(fnCam, &cam);
            if (cam) {
                CamSnapshot cs{};
                if (auto fnPos = ResolveNative(0x60C22E93)) {
                    InvokeNativeVoid(fnPos, cam, &cs.pos.x, &cs.pos.y, &cs.pos.z);
                }
                if (auto fnRot = ResolveNative(0x51A06698)) {
                    InvokeNativeVoid(fnRot, cam, &cs.rotDeg.x, &cs.rotDeg.y, &cs.rotDeg.z);
                }
                if (auto fnFov = ResolveNative(0x7BF4652D)) {
                    InvokeNativeVoid(fnFov, cam, &cs.fovDeg);
                }
                cs.valid = std::isfinite(cs.pos.x) && std::isfinite(cs.rotDeg.z) && cs.fovDeg > 5.0f && cs.fovDeg < 160.0f;
                std::lock_guard<std::mutex> lock(uiMutex_);
                duiCam_ = cs;
            }
        }
    }
    if (!s_loggedFirst) {
        s_loggedFirst = true;
        if (auto fnFade = ResolveNative(0x04D72200)) {
            InvokeNativeVoid(fnFade, uint32_t(0));
        }
        AdapterLog("[Adapter] First OnGameTick exit");
    }
}

bool GTAIVAdapter::ReadLocalPlayerState(PlayerStateSnapshot& out) {
    std::lock_guard<std::mutex> lock(outMutex_);
    if (!outHasLocalState_) return false;
    out = outLocalState_;
    return true;
}

bool GTAIVAdapter::ConsumeLocalShot(Vec3& muzzle, Vec3& target, uint32_t& weaponHash) {
    std::lock_guard<std::mutex> lock(outMutex_);
    while (!outShots_.empty() && UdpSocket::NowMs()-outShots_.front().created > 250) outShots_.pop_front();
    if (outShots_.empty()) return false;
    auto shot = outShots_.front();
    outShots_.pop_front();
    muzzle = shot.muzzle;
    target = shot.target;
    weaponHash = shot.weaponHash;
    return true;
}

bool GTAIVAdapter::ConsumeLocalImpact(LocalImpactReport& out) {
    std::lock_guard<std::mutex> lock(outMutex_);
    if (outImpacts_.empty()) return false;
    out = outImpacts_.front();
    outImpacts_.pop_front();
    return true;
}

void GTAIVAdapter::PushIncomingImpact(uint16_t attackerId, float damage, uint32_t weaponHash, uint8_t hitKind, const Vec3& impulse) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    if (pendingNetOps_.size() < 512) {
        NetOp op{};
        op.kind = NetOp::Kind::IncomingImpact;
        op.playerId = attackerId;
        op.fArg = damage;
        op.uArg = weaponHash;
        op.hitKind = hitKind;
        op.vec0 = impulse;
        op.stampMs = UdpSocket::NowMs();
        pendingNetOps_.push_back(std::move(op));
    }
}

bool GTAIVAdapter::ConsumeLocalExplosion(LocalExplosionReport& out) {
    std::lock_guard<std::mutex> lock(outMutex_);
    if (outExplosions_.empty()) return false;
    out = outExplosions_.front();
    outExplosions_.pop_front();
    return true;
}

void GTAIVAdapter::TriggerRemoteExplosion(const Vec3& pos, uint32_t expType, float radius) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    if (pendingNetOps_.size() < 512) {
        NetOp op{};
        op.kind = NetOp::Kind::RemoteExplosion;
        op.vec0 = pos;
        op.uArg = expType;
        op.fArg = radius;
        pendingNetOps_.push_back(std::move(op));
    }
}

bool GTAIVAdapter::ConsumeLocalVehDamage(LocalVehDamageReport& out) {
    std::lock_guard<std::mutex> lock(outMutex_);
    if (outVehDamages_.empty()) return false;
    out = outVehDamages_.front();
    outVehDamages_.pop_front();
    return true;
}

void GTAIVAdapter::ApplyRemoteVehDamage(uint32_t vehNetId, const Vec3& offset, float damage) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    if (pendingNetOps_.size() < 512) {
        NetOp op{};
        op.kind = NetOp::Kind::RemoteVehDamage;
        op.entityId = vehNetId;
        op.vec0 = offset;
        op.fArg = damage;
        pendingNetOps_.push_back(std::move(op));
    }
}

bool GTAIVAdapter::ConsumeVehicleCreateRequest(VehicleStateSnapshot& vs, uint32_t& localCarHandle) {
    std::lock_guard<std::mutex> lock(outMutex_);
    if (!outHasVehCreate_) return false;
    vs = outVehCreate_;
    localCarHandle = outVehLocalHandle_;
    outHasVehCreate_ = false;
    return true;
}

bool GTAIVAdapter::ConsumeLocalVehicleState(VehicleStateSnapshot& vs) {
    std::lock_guard<std::mutex> lock(outMutex_);
    if (!outHasLocalVehState_) return false;
    vs = outLocalVehState_;
    return true;
}

void GTAIVAdapter::SetLocalAuthority(uint32_t id, bool owned) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    NetOp op{};
    op.kind = NetOp::Kind::SetAuthority;
    op.entityId = id;
    op.flag = owned;
    pendingNetOps_.push_back(std::move(op));
}

void GTAIVAdapter::BindCreatedVehicle(uint32_t localCarHandle, const VehicleStateSnapshot& vs) {
    {
        std::lock_guard<std::mutex> lock(netInMutex_);
        NetOp op{};
        op.kind = NetOp::Kind::BindVeh;
        op.handle = localCarHandle;
        op.vehState = vs;
        pendingNetOps_.push_back(std::move(op));
    }
    AdapterLog("[Adapter] Bound local car handle=" + std::to_string(localCarHandle) + " -> netVehId=" + std::to_string(vs.entityId));
}

void GTAIVAdapter::ApplyLocalSpawn(const Vec3& pos, float health) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    NetOp op{};
    op.kind = NetOp::Kind::LocalSpawn;
    op.vec0 = pos;
    op.fArg = health;
    pendingNetOps_.push_back(std::move(op));
}

bool GTAIVAdapter::SpawnRemotePlayer(uint16_t playerId, const std::string& name, const PlayerStateSnapshot& initial) {
    {
        std::lock_guard<std::mutex> lock(netInMutex_);
        NetOp op{};
        op.kind = NetOp::Kind::SpawnRemote;
        op.playerId = playerId;
        op.str = name;
        op.playerState = initial;
        pendingNetOps_.push_back(std::move(op));
    }
    {
        std::lock_guard<std::mutex> ulk(uiMutex_);
        remoteMeta_[playerId].name = name;
    }
    AdapterLog("[Adapter] Queued remote ped spawn id=" + std::to_string(playerId) +
               " name=" + name + " pos=(" + std::to_string(initial.position.x) + "," +
               std::to_string(initial.position.y) + "," + std::to_string(initial.position.z) + ")");
    return true;
}

void GTAIVAdapter::UpdateRemotePlayer(uint16_t playerId, const PlayerStateSnapshot& state) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    if (pendingNetOps_.size() < 512) {
        NetOp op{};
        op.kind = NetOp::Kind::UpdateRemote;
        op.playerId = playerId;
        op.playerState = state;
        pendingNetOps_.push_back(std::move(op));
    }
}

void GTAIVAdapter::RemoveRemotePlayer(uint16_t playerId) {
    {
        std::lock_guard<std::mutex> lock(netInMutex_);
        NetOp op{};
        op.kind = NetOp::Kind::RemoveRemote;
        op.playerId = playerId;
        pendingNetOps_.push_back(std::move(op));
    }
    {
        std::lock_guard<std::mutex> ulk(uiMutex_);
        remoteMeta_.erase(playerId);
    }
}

bool GTAIVAdapter::CreateNetworkVehicle(const VehicleStateSnapshot& vs) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    NetOp op{};
    op.kind = NetOp::Kind::CreateVeh;
    op.vehState = vs;
    pendingNetOps_.push_back(std::move(op));
    return true;
}

void GTAIVAdapter::UpdateNetworkVehicle(const VehicleStateSnapshot& vs) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    if (pendingNetOps_.size() < 512) {
        NetOp op{};
        op.kind = NetOp::Kind::UpdateVeh;
        op.vehState = vs;
        pendingNetOps_.push_back(std::move(op));
    }
}

void GTAIVAdapter::RemoveNetworkVehicle(uint32_t entityId) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    NetOp op{};
    op.kind = NetOp::Kind::RemoveVeh;
    op.entityId = entityId;
    pendingNetOps_.push_back(std::move(op));
}

void GTAIVAdapter::PutPlayerInVehicle(uint16_t playerId, uint32_t entityId, int8_t seat) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    NetOp op{};
    op.kind = NetOp::Kind::PutInVeh;
    op.playerId = playerId;
    op.entityId = entityId;
    op.seat = seat;
    op.stampMs = UdpSocket::NowMs();
    pendingNetOps_.push_back(std::move(op));
}

void GTAIVAdapter::SetWeather(int weatherId) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    NetOp op{};
    op.kind = NetOp::Kind::SetWeather;
    op.iArg0 = weatherId;
    pendingNetOps_.push_back(std::move(op));
}

void GTAIVAdapter::SetTime(int hour, int minute) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    NetOp op{};
    op.kind = NetOp::Kind::SetTime;
    op.iArg0 = hour;
    op.iArg1 = minute;
    pendingNetOps_.push_back(std::move(op));
}

void GTAIVAdapter::FireRemoteWeaponShot(uint16_t shooter, const Vec3& muzzle, const Vec3& target, uint32_t weaponHash) {
    std::lock_guard<std::mutex> lock(netInMutex_);
    if (pendingNetOps_.size() < 512) {
        NetOp op{};
        op.kind = NetOp::Kind::RemoteShot;
        op.playerId = shooter;
        op.stampMs = UdpSocket::NowMs();
        op.vec0 = muzzle;
        op.vec1 = target;
        op.uArg = weaponHash;
        pendingNetOps_.push_back(std::move(op));
    }
}

void GTAIVAdapter::PushChatMessage(const std::string& sender, const std::string& msg) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    chatLines_.push_back({sender, msg, UdpSocket::NowMs()});
    if (chatLines_.size() > 12) chatLines_.erase(chatLines_.begin());
}

void GTAIVAdapter::PushNotification(const std::string& text) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    activeNotification_ = text;
    notificationUntilMs_.store(UdpSocket::NowMs() + 5000);
}

void GTAIVAdapter::SetPlayerList(const std::vector<OverlayPlayerEntry>& list) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    playerList_ = list;
}

void GTAIVAdapter::PushConsoleLog(const std::string& line) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    consoleLines_.push_back(line);
    if (consoleLines_.size() > 14) consoleLines_.erase(consoleLines_.begin());
}

// Panel coordinates are shared with the overlay quad below.
std::pair<int,int> GTAIVAdapter::ScriptMenuFrame(const std::string& title,
    const std::vector<std::string>& items, int page, int pages) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    if(!g_gameHwnd || GetForegroundWindow()!=g_gameHwnd) return {-1,0};
    bool opened=!scriptMenuActive_.exchange(true);
    int pageHover=0;
    if(opened) {
        menuWheel_.store(0);
        int keys[20]={VK_LBUTTON,VK_RBUTTON,VK_ESCAPE,VK_BACK,VK_PRIOR,VK_NEXT,
                  '1','2','3','4','5','6','7','8','9','0',
                  VK_LEFT,VK_RIGHT,VK_UP,VK_DOWN};
        for(int i=0;i<20;i++) menuKeys_[i]=(GetAsyncKeyState(keys[i])&0x8000)!=0;
        do { ++g_menuCursorAdjust; } while(ShowCursor(TRUE)<0 && g_menuCursorAdjust<4);
        ClipCursor(nullptr);
    }
    scriptMenuUpdated_=UdpSocket::NowMs();
    scriptMenuTitle_=title; scriptMenuItems_=items;
    scriptMenuPage_=page; scriptMenuPages_=pages; scriptMenuHover_=-1;
    POINT pt{}; RECT rc{};
    if(g_gameHwnd && GetCursorPos(&pt) && ScreenToClient(g_gameHwnd,&pt) && GetClientRect(g_gameHwnd,&rc)
       && rc.right>0 && rc.bottom>0) {
        float x=float(pt.x)/rc.right, y=float(pt.y)/rc.bottom;
        if(x>=.64f && x<.98f && y>=.08f && y<.82f) {
            float col=(x-.64f)/.34f*HUD_W;
            float row=(y-.08f)/.74f*HUD_H;
            int i=int((row-62)/34);
            if(row>=62 && row<402 && i>=0 && size_t(i)<items.size()) scriptMenuHover_=i;
            else if(pages>1 && row>=404 && row<=442) {
                if(col>=HUD_W-190 && col<=HUD_W-102) pageHover=-1;
                else if(col>=HUD_W-96 && col<=HUD_W-10) pageHover=1;
            }
        }
    }
    int keys[20]={VK_LBUTTON,VK_RBUTTON,VK_ESCAPE,VK_BACK,VK_PRIOR,VK_NEXT,
                  '1','2','3','4','5','6','7','8','9','0',
                  VK_LEFT,VK_RIGHT,VK_UP,VK_DOWN};
    bool edge[20]{};
    for(int i=0;i<20;i++) {
        bool down=(GetAsyncKeyState(keys[i])&0x8000)!=0;
        edge[i]=down && !menuKeys_[i]; menuKeys_[i]=down;
    }
    int selected=0;
    if(edge[1] || edge[2] || edge[3]) selected=-1;
    else if(edge[0] && scriptMenuHover_>=0) selected=scriptMenuHover_+1;
    else for(int i=6;i<16;i++) if(edge[i] && size_t(i-6)<items.size()) selected=i-5;
    int wheel=menuWheel_.exchange(0);
    int change=edge[4] || edge[16] || edge[18] ? -1 : edge[5] || edge[17] || edge[19] ? 1 : wheel>0 ? -1 : wheel<0 ? 1 : 0;
    if(edge[0] && pageHover!=0) change=pageHover;
    return {selected,change};
}

void GTAIVAdapter::CloseScriptMenu() {
    std::lock_guard<std::mutex> lock(uiMutex_);
    if(scriptMenuActive_.exchange(false)) {
        while(g_menuCursorAdjust>0) { ShowCursor(FALSE); --g_menuCursorAdjust; }
    }
    scriptMenuItems_.clear();
    scriptMenuHover_=-1;
}

void GTAIVAdapter::SetPreloadStandby(bool standby) {
    bool prev = preloadStandby_.exchange(standby);
    if (prev != standby) {
        AdapterLog(standby ? "[Adapter] Preload standby enabled (holding Start menu behind in-game Launcher UI)"
                           : "[Adapter] Preload standby released -> entering game");
    }
}

void GTAIVAdapter::RenderOverlay(void* d3dDevice) {
    if (!g_firstEndSceneReached.exchange(true)) {
        AdapterLog("[Adapter] First EndScene frame reached!");
    }

    auto* dev = static_cast<IDirect3DDevice9*>(d3dDevice);
    if (!dev) return;

    // Sample the render hook even when the HUD is hidden or the game loses focus.
    const auto renderNow = std::chrono::steady_clock::now();
    static auto windowStart = renderNow, lastRender = renderNow;
    static unsigned intervals = 0, stalls = 0;
    static double worstMs = 0;
    static std::string statsLine = "Measuring frame time...";
    double frameMs = std::chrono::duration<double,std::milli>(renderNow-lastRender).count();
    lastRender = renderNow;
    if (frameMs > 0) { ++intervals; worstMs = std::max(worstMs,frameMs); stalls += frameMs >= 33.333; }
    double elapsed = std::chrono::duration<double>(renderNow-windowStart).count();
    if (elapsed >= 1.0) {
        char line[128];
        std::snprintf(line,sizeof(line),"%.0f FPS  |  %.1f ms average  |  %.1f ms peak  |  %u slow frames",
            intervals/elapsed,elapsed*1000/intervals,worstMs,stalls);
        statsLine = line;
        AdapterLog("[Perf] " + statsLine);
        windowStart=renderNow; intervals=stalls=0; worstMs=0;
    }
    const bool statsVisible = g_showStats.load();
    const bool netgraphVisible = g_showNetgraph.load();
    if (!g_gameHwnd) {
        D3DDEVICE_CREATION_PARAMETERS cp{};
        if (SUCCEEDED(dev->GetCreationParameters(&cp)) && cp.hFocusWindow) {
            AttachGameWindowOnce(cp.hFocusWindow);
        }
    } else if (g_brandedHwnd.load() != g_gameHwnd) {
        ApplyFourMWindowBranding(g_gameHwnd);
    }

    // Direct3D can still call EndScene while the window is being minimized.
    // Leave device resources to the normal Reset path during that transition.
    HWND foreground = GetForegroundWindow();
    DWORD foregroundProcess = 0;
    if (foreground) GetWindowThreadProcessId(foreground, &foregroundProcess);
    HWND root = g_gameHwnd ? GetAncestor(g_gameHwnd, GA_ROOT) : nullptr;
    if (!g_gameHwnd || IsIconic(g_gameHwnd) || (root && IsIconic(root)) ||
        !foreground || foregroundProcess != GetCurrentProcessId()) {
        return;
    }

    if(nuiMouseActive_ && !g_nuiCursorAdjust) {
        do { ++g_nuiCursorAdjust; } while(ShowCursor(TRUE)<0 && g_nuiCursorAdjust<4);
    } else if(!nuiMouseActive_ && g_nuiCursorAdjust) {
        while(g_nuiCursorAdjust>0) { ShowCursor(FALSE); --g_nuiCursorAdjust; }
    }
    if (nuiMouseActive_ || scriptMenuActive_) ClipCursor(nullptr);

    // Automatically push past GTA IV Start Menu into Loading/Game once out of preload standby.
    static uint64_t s_lastEnterPressMs = 0;
    if (g_gameHwnd && !preloadStandby_.load() && !g_rageScriptInitialized) {
        uint64_t tickNow = UdpSocket::NowMs();
        if (s_lastEnterPressMs == 0 || tickNow - s_lastEnterPressMs >= 300) {
            s_lastEnterPressMs = tickNow;
            PostMessageW(g_gameHwnd, WM_KEYDOWN, VK_RETURN, 0x001C0001);
            PostMessageW(g_gameHwnd, WM_KEYUP, VK_RETURN, 0xC01C0001);
            HWND fg = GetForegroundWindow();
            HWND root = GetAncestor(g_gameHwnd, GA_ROOT);
            if (fg == g_gameHwnd || (root && fg == root)) {
                keybd_event(VK_RETURN, 0x1C, 0, 0);
                keybd_event(VK_RETURN, 0x1C, KEYEVENTF_KEYUP, 0);
            }
        }
    } else if (preloadStandby_.load()) {
        s_lastEnterPressMs = 0;
    }

    uint64_t nowMsFast = UdpSocket::NowMs();
    if (scriptMenuActive_) {
        bool expired = false;
        { std::lock_guard<std::mutex> lock(uiMutex_); expired = nowMsFast > scriptMenuUpdated_ + 700; }
        if (expired) CloseScriptMenu();
    }
    const bool showStartupSplash = preloadStandby_.load() && !launcherFrameLoaded_.load();
    bool hasDuis = false;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        for (const auto& [did, dd] : duiDraws_) {
            if (nowMsFast <= dd.untilMs) { hasDuis = true; break; }
        }
    }
    if (!statsVisible && !netgraphVisible && !hasDuis && !showStartupSplash && !scriptMenuActive_.load() && !consoleOpen_.load() && !showPlayerList_.load() &&
        nowMsFast >= notificationUntilMs_.load()) {
        return;
    }

    // Use a full D3D9 stateblock so we never corrupt GTA IV's deferred shaders/render targets
    if(!g_overlayState && FAILED(dev->CreateStateBlock(D3DSBT_ALL,&g_overlayState))) return;
    auto* sb=g_overlayState;
    if(!sb || FAILED(sb->Capture())) return;

    if (showStartupSplash) {
        D3DVIEWPORT9 vp{};
        if (SUCCEEDED(dev->GetViewport(&vp)) && vp.Width > 0 && vp.Height > 0) {
            D3DRECT fullRect{
                static_cast<LONG>(vp.X),
                static_cast<LONG>(vp.Y),
                static_cast<LONG>(vp.X + vp.Width),
                static_cast<LONG>(vp.Y + vp.Height)
            };
            dev->Clear(1, &fullRect, D3DCLEAR_TARGET, D3DCOLOR_ARGB(255, 18, 19, 22), 1.0f, 0);
            if (EnsureLogoTexture(dev)) {
                float logoW = std::clamp(static_cast<float>(vp.Width) * 0.28f, 180.0f, 440.0f);
                float logoH = logoW * (static_cast<float>(g_logoTexH) / static_cast<float>(g_logoTexW));
                float cx = vp.X + vp.Width * 0.5f;
                float cy = vp.Y + vp.Height * 0.5f;
                float left = cx - logoW * 0.5f - 0.5f;
                float top = cy - logoH * 0.5f - 0.5f;
                float right = left + logoW;
                float bottom = top + logoH;
                dev->SetPixelShader(nullptr);
                dev->SetVertexShader(nullptr);
                dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
                dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
                dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
                dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
                dev->SetTexture(0, g_logoTex);
                dev->SetFVF(HUD_FVF);
                HudVertex quad[4] = {
                    {left, top, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 0.0f},
                    {right, top, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 0.0f},
                    {left, bottom, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 1.0f},
                    {right, bottom, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 1.0f},
                };
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(HudVertex));
                dev->SetTexture(0, nullptr);
            }
        }
        sb->Apply();
        return;
    }

    if (EnsureOverlaySurface(dev)) {



    std::vector<OverlayChatLine> chatCopy;
    std::vector<OverlayPlayerEntry> playersCopy;
    std::vector<std::string> consoleCopy;
    std::string notif;
    bool chatOpenCopy = false;
    bool consoleOpenCopy = false;
    bool showListCopy = false, menuCopy = false;
    int menuHover=-1, menuPage=1, menuPages=1;
    std::string menuTitle;
    std::vector<std::string> menuItems;
    std::string chatInputCopy;
    std::string consoleInputCopy;
    std::string consoleFilterCopy;
    OverlayNetTelemetry netCopy{};
    std::vector<std::string> resmonCopy;
    uint64_t nowMs = nowMsFast;

    // Lightweight frame-time history & CPU/RAM/VRAM sampling for F9 Performance Overlay
    static uint64_t s_lastPerfFrameMs = 0;
    static float s_frameTimesMs[60] = {};
    static int s_frameTimeHead = 0;
    static uint64_t s_lastSysSampleMs = 0;
    static float s_cpuPct = 0.0f;
    static float s_ramMb = 0.0f;
    static float s_vramFreeMb = 0.0f;
    static float s_fpsLive = 0.0f;
    static ULARGE_INTEGER s_prevSysTime{}, s_prevKernelTime{}, s_prevUserTime{};
    if (s_lastPerfFrameMs != 0 && nowMs > s_lastPerfFrameMs) {
        float dt = static_cast<float>(nowMs - s_lastPerfFrameMs);
        if (dt > 0.0f && dt < 500.0f) {
            s_frameTimesMs[s_frameTimeHead] = dt;
            s_frameTimeHead = (s_frameTimeHead + 1) % 60;
            s_fpsLive = (s_fpsLive <= 0.1f) ? (1000.0f / dt) : (s_fpsLive * 0.88f + (1000.0f / dt) * 0.12f);
        }
    }
    s_lastPerfFrameMs = nowMs;
    if (netgraphVisible && nowMs - s_lastSysSampleMs >= 500) {
        s_lastSysSampleMs = nowMs;
        PROCESS_MEMORY_COUNTERS pmc{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
            s_ramMb = static_cast<float>(pmc.WorkingSetSize) / (1024.0f * 1024.0f);
        }
        if (dev) {
            s_vramFreeMb = static_cast<float>(dev->GetAvailableTextureMem()) / (1024.0f * 1024.0f);
        }
        FILETIME ftNow{}, ftCreate{}, ftExit{}, ftKernel{}, ftUser{};
        GetSystemTimeAsFileTime(&ftNow);
        if (GetProcessTimes(GetCurrentProcess(), &ftCreate, &ftExit, &ftKernel, &ftUser)) {
            ULARGE_INTEGER uNow{}, uK{}, uU{};
            uNow.LowPart = ftNow.dwLowDateTime; uNow.HighPart = ftNow.dwHighDateTime;
            uK.LowPart = ftKernel.dwLowDateTime; uK.HighPart = ftKernel.dwHighDateTime;
            uU.LowPart = ftUser.dwLowDateTime; uU.HighPart = ftUser.dwHighDateTime;
            if (s_prevSysTime.QuadPart != 0 && uNow.QuadPart > s_prevSysTime.QuadPart) {
                double procDelta = static_cast<double>((uK.QuadPart - s_prevKernelTime.QuadPart) + (uU.QuadPart - s_prevUserTime.QuadPart));
                double sysDelta = static_cast<double>(uNow.QuadPart - s_prevSysTime.QuadPart);
                SYSTEM_INFO si{}; GetSystemInfo(&si);
                double cores = si.dwNumberOfProcessors > 0 ? static_cast<double>(si.dwNumberOfProcessors) : 1.0;
                s_cpuPct = static_cast<float>(std::clamp((procDelta / (sysDelta * cores)) * 100.0, 0.0, 100.0));
            }
            s_prevSysTime = uNow; s_prevKernelTime = uK; s_prevUserTime = uU;
        }
    }

    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        menuCopy=scriptMenuActive_.load();
        if(menuCopy) {
            menuTitle=scriptMenuTitle_; menuItems=scriptMenuItems_;
            menuHover=scriptMenuHover_; menuPage=scriptMenuPage_; menuPages=scriptMenuPages_;
        }
        if (showPlayerList_) playersCopy = playerList_;
        if (consoleOpen_) {
            consoleFilterCopy = consoleFilter_;
            if (consoleFilterCopy.empty()) {
                consoleCopy = consoleLines_;
            } else {
                std::string needle = consoleFilterCopy;
                for (char& ch : needle) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                for (const auto& line : consoleLines_) {
                    std::string low = line;
                    for (char& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    if (low.find(needle) != std::string::npos) consoleCopy.push_back(line);
                }
            }
        }
        if (netgraphVisible) {
            netCopy = netTelemetry_;
            resmonCopy = resmonLines_;
        }
        consoleOpenCopy = consoleOpen_.load();
        showListCopy = showPlayerList_.load();
        consoleInputCopy = consoleInput_;
        if (nowMs < notificationUntilMs_.load()) notif = activeNotification_;
    }

    // Reuse the uploaded texture while its contents are unchanged.
    static std::string lastSurface;
    std::string surfaceKey=std::to_string(menuCopy)+"|"+menuTitle+"|"+std::to_string(menuHover)+
        "|"+std::to_string(menuPage)+"|"+std::to_string(menuPages)+
        "|"+std::to_string(consoleOpenCopy)+"|"+std::to_string(showListCopy)+"|"+consoleInputCopy+"|"+consoleFilterCopy+"|"+notif+
        "|ng="+std::to_string(netgraphVisible);
    if (statsVisible) surfaceKey += statsLine;
    if (netgraphVisible) {
        surfaceKey += "|" + std::to_string(static_cast<int>(s_fpsLive)) + "|" + std::to_string(static_cast<int>(s_cpuPct)) +
                      "|" + std::to_string(static_cast<int>(s_ramMb)) + "|" + std::to_string(static_cast<int>(s_vramFreeMb)) +
                      "|" + std::to_string(netCopy.rttMs) + "|" + std::to_string(netCopy.txBytesPerSec) +
                      "|" + std::to_string(netCopy.rxBytesPerSec) + "|" + std::to_string(netCopy.clones) +
                      "|" + std::to_string(s_frameTimeHead) + "|" + statsLine;
        for (const auto& rl : resmonCopy) surfaceKey += "|" + rl;
    }
    for(auto& s:menuItems) surfaceKey+="|"+s;
    for(auto& s:consoleCopy) surfaceKey+="|"+s;
    for(auto& p:playersCopy) surfaceKey+="|"+p.name+std::to_string(p.id)+std::to_string(p.pingMs);
    if(surfaceKey!=lastSurface || !g_hudUploaded) {
    std::memset(g_dibBits,0,HUD_W*HUD_H*4);
    if(menuCopy) {
        auto fill=[](int x,int y,int r,int b,COLORREF color) {
            RECT rect{x,y,r,b}; HBRUSH brush=CreateSolidBrush(color);
            FillRect(g_memDc,&rect,brush); DeleteObject(brush);
        };
        fill(0,0,HUD_W,HUD_H,RGB(22,25,30));
        fill(0,0,HUD_W,52,RGB(47,53,62));
        DrawHudTextLine(18,15,RGB(255,255,255),menuTitle);
        for(size_t i=0;i<menuItems.size();i++) {
            int y=62+int(i)*34;
            fill(10,y,HUD_W-10,y+31,int(i)==menuHover ? RGB(55,91,122) : RGB(36,40,47));
            DrawHudTextLine(18,y+5,RGB(235,238,242),std::to_string((int(i)+1)%10)+". "+menuItems[i]);
        }
        DrawHudTextLine(18,412,RGB(180,190,204),"Page "+std::to_string(menuPage)+"/"+
            std::to_string(menuPages)+"   Arrows / PgUp-PgDn / Wheel   Esc");
        if(menuPages>1) {
            fill(HUD_W-190,406,HUD_W-102,438,menuPage>1 ? RGB(55,91,122) : RGB(32,36,42));
            DrawHudTextLine(HUD_W-176,412,RGB(255,255,255),"< Prev");
            fill(HUD_W-96,406,HUD_W-10,438,menuPage<menuPages ? RGB(55,91,122) : RGB(32,36,42));
            DrawHudTextLine(HUD_W-80,412,RGB(255,255,255),"Next >");
        }
    }
    if (!menuCopy && (consoleOpenCopy || showListCopy || !notif.empty())) {
    DrawHudTextLine(14, 10, RGB(249, 115, 22), "FOURM GTA IV MP  |  TAB: Players  F8: Console");

    int y = 40;
    if (consoleOpenCopy) {
        RECT conBg{8, 34, HUD_W - 8, HUD_H - 12};
        HBRUSH cBrush = CreateSolidBrush(RGB(12, 15, 22));
        FillRect(g_memDc, &conBg, cBrush);
        DeleteObject(cBrush);
        std::string hdr = "=== FOURM F8 CONSOLE  (Up/Down: history | filter <txt> | copy | clear | netgraph | resmon | status | reconnect | quit) ===";
        if (!consoleFilterCopy.empty()) hdr += "  [filter=" + consoleFilterCopy + "]";
        DrawHudTextLine(14, y, RGB(249, 115, 22), hdr);
        y += 22;
        size_t maxLines = 18;
        size_t startIdx = consoleCopy.size() > maxLines ? (consoleCopy.size() - maxLines) : 0;
        for (size_t i = startIdx; i < consoleCopy.size(); ++i) {
            const auto& cl = consoleCopy[i];
            COLORREF col = RGB(203, 213, 225);
            if (cl.find("ERR") != std::string::npos || cl.find("Err") != std::string::npos ||
                cl.find("CRASH") != std::string::npos || cl.find("FATAL") != std::string::npos) {
                col = RGB(248, 113, 113);
            } else if (cl.find("Warn") != std::string::npos || cl.find("WARN") != std::string::npos) {
                col = RGB(251, 191, 36);
            } else if (cl.find("[Net]") != std::string::npos || cl.find("[Sync]") != std::string::npos) {
                col = RGB(56, 189, 248);
            } else if (cl.find("[Lua]") != std::string::npos || cl.find("[Resource]") != std::string::npos) {
                col = RGB(74, 222, 128);
            }
            DrawHudTextLine(14, y, col, cl);
            y += 18;
        }
        DrawHudTextLine(14, HUD_H - 42, RGB(56, 189, 248), "f8> " + consoleInputCopy + "_");
    }
    if (!notif.empty()) {
        DrawHudTextLine(14, HUD_H - 34, RGB(74, 222, 128), "[Notice] " + notif);
    }
    if (showListCopy) {
        int py = 40;
        DrawHudTextLine(340, 10, RGB(249, 115, 22), "Players (" + std::to_string(playersCopy.size()) + ")");
        for (const auto& p : playersCopy) {
            DrawHudTextLine(340, py, RGB(226, 232, 240), "#" + std::to_string(p.id) + " " + p.name + " (" + std::to_string(p.pingMs) + "ms)");
            py += 20;
            if (py > HUD_H - 30) break;
        }
    }

    } // HUD content
    if (statsVisible && !menuCopy) DrawHudTextLine(14,HUD_H-58,RGB(225,238,245),statsLine);
    if (netgraphVisible && !menuCopy) {
        const int gx = HUD_W - 450;
        RECT ngRect{gx - 10, 8, HUD_W - 8, 330};
        HBRUSH ngBg = CreateSolidBrush(RGB(12, 16, 24));
        FillRect(g_memDc, &ngRect, ngBg);
        DeleteObject(ngBg);
        DrawHudTextLine(gx, 12, RGB(249, 115, 22), "FOURM PERFORMANCE & RESMON (F9)");
        char hwBuf[192];
        std::snprintf(hwBuf, sizeof(hwBuf),
            "FPS: %.0f (%.1fms)  CPU: %.1f%%  RAM: %.0fMB  VRAM Free: %.0fMB",
            s_fpsLive, (s_fpsLive > 0.1f ? 1000.0f / s_fpsLive : 0.0f),
            s_cpuPct, s_ramMb, s_vramFreeMb);
        DrawHudTextLine(gx, 32, RGB(74, 222, 128), hwBuf);

        // 60-sample frame-time sparkline graph
        const int graphX = gx;
        const int graphY = 54;
        const int graphW = 420;
        const int graphH = 44;
        RECT gBox{graphX, graphY, graphX + graphW, graphY + graphH};
        HBRUSH gBg = CreateSolidBrush(RGB(20, 26, 38));
        FillRect(g_memDc, &gBox, gBg);
        DeleteObject(gBg);
        for (int i = 0; i < 60; ++i) {
            int idx = (s_frameTimeHead + i) % 60;
            float ft = s_frameTimesMs[idx];
            if (ft <= 0.0f) continue;
            int barH = std::clamp(static_cast<int>((ft / 50.0f) * graphH), 2, graphH);
            COLORREF bCol = (ft <= 17.5f) ? RGB(74, 222, 128) : ((ft <= 34.0f) ? RGB(251, 191, 36) : RGB(248, 113, 113));
            RECT bar{graphX + i * 7, graphY + graphH - barH, graphX + i * 7 + 5, graphY + graphH};
            HBRUSH bb = CreateSolidBrush(bCol);
            FillRect(g_memDc, &bar, bb);
            DeleteObject(bb);
        }

        char netBuf[192];
        std::snprintf(netBuf, sizeof(netBuf),
            "RTT: %ums  Loss/Retry: %u/%u  TX: %.1f KB/s  RX: %.1f KB/s",
            netCopy.rttMs, netCopy.gaps, netCopy.retries,
            netCopy.txBytesPerSec / 1024.0, netCopy.rxBytesPerSec / 1024.0);
        DrawHudTextLine(gx, 106, RGB(56, 189, 248), netBuf);
        std::snprintf(netBuf, sizeof(netBuf),
            "Clones: %u  Players: %u  Vehicles: %u  SyncUs: %.0f",
            netCopy.clones, netCopy.remotePlayers, netCopy.remoteVehicles, syncUs_);
        DrawHudTextLine(gx, 126, RGB(148, 163, 184), netBuf);
        DrawHudTextLine(gx, 150, RGB(249, 115, 22), "RESOURCE MONITOR (CPU / tick):");
        int ry = 170;
        if (resmonCopy.empty()) {
            DrawHudTextLine(gx, ry, RGB(148, 163, 184), "  (sampling active Lua threads...)");
        } else {
            for (const auto& rl : resmonCopy) {
                bool laggy = (rl.find("ms") != std::string::npos && rl.find("0.") == std::string::npos) ||
                             rl.find("LAG") != std::string::npos;
                DrawHudTextLine(gx, ry, laggy ? RGB(248, 113, 113) : RGB(74, 222, 128), "  " + rl);
                ry += 18;
                if (ry > 312) break;
            }
        }
    }
    auto* px = static_cast<uint32_t*>(g_dibBits);
    for (int i = 0; i < HUD_W * HUD_H; ++i) {
        if ((px[i] & 0x00FFFFFFu) != 0) {
            px[i] |= 0xFF000000u;
        }
    }

    D3DLOCKED_RECT lr{};
    if (SUCCEEDED(g_hudTex->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) {
        for (int row = 0; row < HUD_H; ++row) {
            std::memcpy(static_cast<uint8_t*>(lr.pBits) + row * lr.Pitch, px + row * HUD_W, HUD_W * 4);
        }
        g_hudTex->UnlockRect(0);
        g_hudUploaded=true;
        lastSurface=surfaceKey;
    }
    } // texture changed

    if (!menuCopy && (consoleOpenCopy || showListCopy || !notif.empty())) {
    D3DRECT statusBar{10, 8, 360, 34};
    dev->Clear(1, &statusBar, D3DCLEAR_TARGET, D3DCOLOR_ARGB(185, 11, 14, 20), 1.0f, 0);
    if (consoleOpenCopy) {
        D3DRECT conBg{10, 36, HUD_W - 4, HUD_H - 10};
        dev->Clear(1, &conBg, D3DCLEAR_TARGET, D3DCOLOR_ARGB(225, 9, 12, 18), 1.0f, 0);
    }
    }
    if (statsVisible || netgraphVisible || menuCopy || consoleOpenCopy || showListCopy || !notif.empty()) {
    dev->SetPixelShader(nullptr);
    dev->SetVertexShader(nullptr);
    dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    dev->SetTexture(0, g_hudTex);
    dev->SetFVF(HUD_FVF);

    const float x0 = 0.0f, y0 = 0.0f;
    const float x1 = static_cast<float>(HUD_W), y1 = static_cast<float>(HUD_H);
    float left=x0, top=y0, right=x1, bottom=y1;
    if(menuCopy) {
        D3DVIEWPORT9 vp{};
        if(SUCCEEDED(dev->GetViewport(&vp))) {
            left=vp.X+vp.Width*.64f; top=vp.Y+vp.Height*.08f;
            right=vp.X+vp.Width*.98f; bottom=vp.Y+vp.Height*.82f;
        }
    }
    HudVertex quad[4] = {
        {left, top, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 0.0f},
        {right, top, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 0.0f},
        {left, bottom, 0.0f, 1.0f, 0xFFFFFFFF, 0.0f, 1.0f},
        {right, bottom, 0.0f, 1.0f, 0xFFFFFFFF, 1.0f, 1.0f},
    };
    dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(HudVertex));
    }
    }

    if (hasDuis) {
        std::vector<Dui3DDraw> drawsCopy;
        CamSnapshot camCopy{};
        DuiFrameFetcherFn fetcher;
        {
            std::lock_guard<std::mutex> lock(uiMutex_);
            camCopy = duiCam_;
            fetcher = duiFetcher_;
            for (const auto& [did, dd] : duiDraws_) {
                if (nowMsFast <= dd.untilMs) drawsCopy.push_back(dd);
            }
        }
        D3DVIEWPORT9 vp{};
        if (camCopy.valid && fetcher && SUCCEEDED(dev->GetViewport(&vp)) && vp.Width > 0 && vp.Height > 0) {
            constexpr float kD2R = 0.01745329252f;
            auto makeBasis = [&](const Vec3& rotDeg, Vec3& outRight, Vec3& outFwd, Vec3& outUp) {
                float p = rotDeg.x * kD2R;
                float r = rotDeg.y * kD2R;
                float y = rotDeg.z * kD2R;
                float cp = std::cos(p), sp = std::sin(p);
                float cy = std::cos(y), sy = std::sin(y);
                Vec3 fwd{-sy * cp, cy * cp, sp};
                Vec3 r0{cy, sy, 0.0f};
                Vec3 u0{
                    r0.y * fwd.z - r0.z * fwd.y,
                    r0.z * fwd.x - r0.x * fwd.z,
                    r0.x * fwd.y - r0.y * fwd.x
                };
                // Normalize u0 (cross(right, forward) Wait: at yaw=0, fwd=(0,1,0), r0=(1,0,0), cross(r0, fwd)=(0,0,1)=+Z UP!)
                float cr = std::cos(r), sr = std::sin(r);
                outFwd = fwd;
                outRight = {r0.x * cr + u0.x * sr, r0.y * cr + u0.y * sr, r0.z * cr + u0.z * sr};
                outUp = {u0.x * cr - r0.x * sr, u0.y * cr - r0.y * sr, u0.z * cr - r0.z * sr};
            };
            Vec3 cRight{}, cFwd{}, cUp{};
            makeBasis(camCopy.rotDeg, cRight, cFwd, cUp);
            float fovY = std::clamp(camCopy.fovDeg, 15.0f, 135.0f) * kD2R;
            float tanY = std::tan(fovY * 0.5f);
            float tanX = tanY * (static_cast<float>(vp.Width) / static_cast<float>(vp.Height));

            auto projectPt = [&](const Vec3& wp, float& sx, float& sy, float& depth) -> bool {
                Vec3 d{wp.x - camCopy.pos.x, wp.y - camCopy.pos.y, wp.z - camCopy.pos.z};
                depth = d.x * cFwd.x + d.y * cFwd.y + d.z * cFwd.z;
                if (depth <= 0.1f) return false;
                float vx = d.x * cRight.x + d.y * cRight.y + d.z * cRight.z;
                float vy = d.x * cUp.x + d.y * cUp.y + d.z * cUp.z;
                float ndcX = vx / (depth * tanX);
                float ndcY = vy / (depth * tanY);
                sx = vp.X + (0.5f + 0.5f * ndcX) * vp.Width;
                sy = vp.Y + (0.5f - 0.5f * ndcY) * vp.Height;
                return std::isfinite(sx) && std::isfinite(sy);
            };

            dev->SetPixelShader(nullptr);
            dev->SetVertexShader(nullptr);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
            dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            dev->SetFVF(HUD_FVF);

            std::vector<uint32_t> argb;
            for (const auto& dr : drawsCopy) {
                auto& dtex = g_duiTextures[dr.duiId];
                int fw = 0, fh = 0;
                if (fetcher(dr.duiId, dtex.rev, fw, fh, argb) && fw > 0 && fh > 0 && argb.size() >= static_cast<size_t>(fw) * fh) {
                    if (!dtex.tex || dtex.w != fw || dtex.h != fh) {
                        if (dtex.tex) { dtex.tex->Release(); dtex.tex = nullptr; }
                        if (SUCCEEDED(dev->CreateTexture(static_cast<UINT>(fw), static_cast<UINT>(fh), 1,
                                                         D3DUSAGE_DYNAMIC, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &dtex.tex, nullptr))) {
                            dtex.w = fw;
                            dtex.h = fh;
                        }
                    }
                    if (dtex.tex) {
                        D3DLOCKED_RECT lr{};
                        if (SUCCEEDED(dtex.tex->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) {
                            for (int row = 0; row < fh; ++row) {
                                std::memcpy(static_cast<uint8_t*>(lr.pBits) + row * lr.Pitch,
                                            argb.data() + static_cast<size_t>(row) * fw,
                                            static_cast<size_t>(fw) * 4);
                            }
                            dtex.tex->UnlockRect(0);
                        }
                    }
                }
                if (!dtex.tex) continue;

                Vec3 qR{}, qF{}, qU{};
                if (std::abs(dr.rotDeg.x) < 0.01f && std::abs(dr.rotDeg.y) < 0.01f && std::abs(dr.rotDeg.z) < 0.01f) {
                    // Billboard facing camera when no rotation specified
                    qR = cRight;
                    qU = cUp;
                } else {
                    makeBasis(dr.rotDeg, qR, qF, qU);
                }
                float hw = dr.w * 0.5f, hh = dr.h * 0.5f;
                Vec3 tl{dr.pos.x - qR.x * hw + qU.x * hh, dr.pos.y - qR.y * hw + qU.y * hh, dr.pos.z - qR.z * hw + qU.z * hh};
                Vec3 tr{dr.pos.x + qR.x * hw + qU.x * hh, dr.pos.y + qR.y * hw + qU.y * hh, dr.pos.z + qR.z * hw + qU.z * hh};
                Vec3 bl{dr.pos.x - qR.x * hw - qU.x * hh, dr.pos.y - qR.y * hw - qU.y * hh, dr.pos.z - qR.z * hw - qU.z * hh};
                Vec3 br{dr.pos.x + qR.x * hw - qU.x * hh, dr.pos.y + qR.y * hw - qU.y * hh, dr.pos.z + qR.z * hw - qU.z * hh};
                float sx0, sy0, d0, sx1, sy1, d1, sx2, sy2, d2, sx3, sy3, d3;
                if (!projectPt(tl, sx0, sy0, d0) || !projectPt(tr, sx1, sy1, d1) ||
                    !projectPt(bl, sx2, sy2, d2) || !projectPt(br, sx3, sy3, d3)) {
                    continue;
                }
                uint32_t alphaByte = static_cast<uint32_t>(std::clamp(dr.alpha, 0.0f, 1.0f) * 255.0f);
                DWORD col = (alphaByte << 24) | 0x00FFFFFFu;
                HudVertex quad[4] = {
                    {sx0, sy0, 0.0f, 1.0f / d0, col, 0.0f, 0.0f},
                    {sx1, sy1, 0.0f, 1.0f / d1, col, 1.0f, 0.0f},
                    {sx2, sy2, 0.0f, 1.0f / d2, col, 0.0f, 1.0f},
                    {sx3, sy3, 0.0f, 1.0f / d3, col, 1.0f, 1.0f},
                };
                dev->SetTexture(0, dtex.tex);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(HudVertex));
            }
            dev->SetTexture(0, nullptr);
        }
    }

    sb->Apply();

}

bool GTAIVAdapter::IsNativeMenuOpen() const {
    if (g_gtaBase) {
        return *reinterpret_cast<const volatile uint8_t*>(g_gtaBase + 0xCC7F6F) != 0;
    }
    return menuOpen_;
}

void* GTAIVAdapter::GetGameWindowHandle() const {
    return g_gameHwnd;
}

bool GTAIVAdapter::GetEmbeddedLogoPng(std::vector<uint8_t>& out) {
    return LoadEmbeddedLogoRaw(out);
}

bool GTAIVAdapter::PollGameWindow() {
    if (!g_gameHwnd) {
        EnumCurPidWndCtx ctx{GetCurrentProcessId(), nullptr};
        EnumWindows(EnumCurPidWindowProc, reinterpret_cast<LPARAM>(&ctx));
        if (ctx.best && IsWindow(ctx.best)) {
            AttachGameWindowOnce(ctx.best);
        }
    } else if (g_brandedHwnd.load() != g_gameHwnd) {
        ApplyFourMWindowBranding(g_gameHwnd);
    } else {
        static uint64_t s_nextDispCheckMs = 0;
        static int s_lastMode = -1, s_lastW = -1, s_lastH = -1;
        uint64_t nowMs = GetTickCount64();
        if (nowMs >= s_nextDispCheckMs) {
            s_nextDispCheckMs = nowMs + 1000;
            FourMDisplayConfig cfg = ReadFourMDisplayConfig();
            if (cfg.mode != s_lastMode || cfg.width != s_lastW || cfg.height != s_lastH) {
                s_lastMode = cfg.mode;
                s_lastW = cfg.width;
                s_lastH = cfg.height;
                ApplyDisplayModeToWindow(g_gameHwnd, cfg);
            }
        }
    }
    return g_gameHwnd != nullptr;
}

void GTAIVAdapter::ObserveScriptAnimation(uint32_t ped, const char* group, const char* name,
                                          float blendIn, float speed, uint16_t animFlags, float startPhase) {
    if (!group || !name || !ped || ped != GetLocalPedHandle() ||
        !ValidAnimLabel(group) || !ValidAnimLabel(name)) return;
    scriptGroup_ = group;
    scriptAnim_ = name;
    scriptBlendIn_ = std::clamp(blendIn > 0.05f ? blendIn : 8.0f, 0.1f, 25.5f);
    scriptSpeed_ = std::clamp(speed > 0.05f ? speed : 1.0f, 0.1f, 25.5f);
    scriptAnimFlags_ = animFlags;
    scriptStartPhase_ = std::clamp(startPhase, 0.0f, 1.0f);
}

uint32_t GTAIVAdapter::GetLocalPedHandle() const {
    static NativeHandlerFn fnGetPlayerChar = nullptr;
    if (!fnGetPlayerChar && findNativeAddr_) {
        fnGetPlayerChar = const_cast<GTAIVAdapter*>(this)->ResolveNative(HASH_GET_PLAYER_CHAR);
    }
    if (!fnGetPlayerChar) return 0;
    uint32_t ped = 0;
    InvokeNativeVoid(fnGetPlayerChar, uint32_t(0), reinterpret_cast<uint32_t>(&ped));
    return ped;
}

std::vector<uint16_t> GTAIVAdapter::ActiveRemoteIds() {
    std::lock_guard<std::mutex> lock(uiMutex_);
    std::vector<uint16_t> ids;
    ids.reserve(remoteMeta_.size());
    for (const auto& entry : remoteMeta_) ids.push_back(entry.first);
    std::sort(ids.begin(), ids.end());
    return ids;
}

bool GTAIVAdapter::IsRemotePlayerActive(uint16_t serverId) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(uiMutex_));
    return remoteMeta_.find(serverId) != remoteMeta_.end();
}

uint32_t GTAIVAdapter::GetRemotePedHandle(uint16_t serverId) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(uiMutex_));
    auto it = remoteMeta_.find(serverId);
    if (it != remoteMeta_.end()) return it->second.nativeHandle;
    return 0;
}

std::string GTAIVAdapter::GetRemotePlayerName(uint16_t serverId) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(uiMutex_));
    auto it = remoteMeta_.find(serverId);
    if (it != remoteMeta_.end()) return it->second.name;
    return {};
}

bool GTAIVAdapter::HandleWindowMessage(unsigned int msg, uintptr_t wParam, intptr_t lParam) {
    if (msg == WM_APP + 78 && g_gameHwnd) {
        HWND root = GetAncestor(g_gameHwnd, GA_ROOT);
        HWND fg = GetForegroundWindow();
        DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        DWORD curTid = GetCurrentThreadId();
        bool attached = (fgTid && fgTid != curTid) && AttachThreadInput(fgTid, curTid, TRUE);
        if (root) {
            SetForegroundWindow(root);
            BringWindowToTop(root);
        } else {
            SetForegroundWindow(g_gameHwnd);
        }
        SetActiveWindow(g_gameHwnd);
        HWND prevFocus = ::SetFocus(g_gameHwnd);
        if (attached) AttachThreadInput(fgTid, curTid, FALSE);
        // Re-notify GTA IV's original WndProc so DirectInput mouse/camera immediately re-acquires after closing NUI (e.g. chat).
        if (g_origWndProc) {
            CallWindowProcW(g_origWndProc, g_gameHwnd, WM_ACTIVATEAPP, TRUE, 0);
            CallWindowProcW(g_origWndProc, g_gameHwnd, WM_ACTIVATE, WA_ACTIVE, 0);
            CallWindowProcW(g_origWndProc, g_gameHwnd, WM_SETFOCUS, reinterpret_cast<WPARAM>(prevFocus), 0);
        }
        RECT cr{};
        if (GetClientRect(g_gameHwnd, &cr)) {
            POINT pt{(cr.right - cr.left) / 2, (cr.bottom - cr.top) / 2};
            ClientToScreen(g_gameHwnd, &pt);
            SetCursorPos(pt.x, pt.y);
        }
        GTAIVAdapter::Log("[NUI] Restored game focus fg=" + std::to_string(GetForegroundWindow() == (root ? root : g_gameHwnd)) +
                          " focus=" + std::to_string(::GetFocus() == g_gameHwnd) +
                          " attached=" + std::to_string(attached));
        return true;
    }
    // Keep GTA IV running live when switching to other windows (Chrome, ChatGPT, etc.) in windowed mode.
    // Still release ClipCursor and our custom cursors, and let minimize (Win+D / SIZE_MINIMIZED) pass through.
    if (msg == WM_KILLFOCUS || (msg == WM_ACTIVATEAPP && !wParam) ||
        (msg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE)) {
        HWND targetHwnd = (msg == WM_KILLFOCUS) ? reinterpret_cast<HWND>(wParam)
                        : (msg == WM_ACTIVATE)  ? reinterpret_cast<HWND>(lParam)
                                                : GetForegroundWindow();
        if (!targetHwnd) targetHwnd = GetForegroundWindow();
        DWORD targetPid = 0;
        if (targetHwnd) GetWindowThreadProcessId(targetHwnd, &targetPid);
        if (nuiMouseActive_ && targetPid == GetCurrentProcessId()) {
            ClipCursor(nullptr);
            return true;
        }
        showPlayerList_ = false;
        ClipCursor(nullptr);
        while (g_nuiCursorAdjust > 0) { ShowCursor(FALSE); --g_nuiCursorAdjust; }
        while (g_menuCursorAdjust > 0) { ShowCursor(FALSE); --g_menuCursorAdjust; }
        if (g_gameHwnd && !IsIconic(g_gameHwnd)) {
            return true;
        }
        return false;
    }
    if (msg == WM_SIZE && wParam == SIZE_MINIMIZED) {
        showPlayerList_ = false;
        ClipCursor(nullptr);
        while (g_nuiCursorAdjust > 0) { ShowCursor(FALSE); --g_nuiCursorAdjust; }
        while (g_menuCursorAdjust > 0) { ShowCursor(FALSE); --g_menuCursorAdjust; }
        return false;
    }
    if (scriptMenuActive_) {
        if (msg==WM_MOUSEWHEEL) { AddScriptMenuWheel(GET_WHEEL_DELTA_WPARAM(wParam)); return true; }
        if (msg==WM_SETCURSOR) { SetCursor(LoadCursorA(nullptr, IDC_ARROW)); return true; }
        if (msg==WM_MOUSEMOVE || msg==WM_LBUTTONDOWN || msg==WM_LBUTTONUP ||
            msg==WM_RBUTTONDOWN || msg==WM_RBUTTONUP) return true;
        if ((msg==WM_KEYDOWN || msg==WM_KEYUP) && (wParam==VK_ESCAPE || wParam==VK_BACK ||
            (wParam>= '0' && wParam<= '9') || wParam==VK_PRIOR || wParam==VK_NEXT)) return true;
    }
    if (nuiMouseActive_) {
        if (msg == WM_SETCURSOR) {
            SetCursor(LoadCursorA(nullptr, IDC_ARROW));
            return true;
        }
        if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ||
            msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP || msg == WM_MOUSEWHEEL) {
            ClipCursor(nullptr);
            return true;
        }
    }
    // Native SET_PLAYER_CONTROL(player, false) disables gameplay controls inside GTA IV
    // without blocking HTML/WebView2 typing (login, chat), ESC, F8, F9, or F12.
    if (msg == WM_KEYDOWN) {
        if (wParam == VK_F10) {
            menuOpen_ = !menuOpen_;
            if (g_origWndProc && g_gameHwnd) {
                CallWindowProcW(g_origWndProc, g_gameHwnd, WM_KEYDOWN, VK_ESCAPE, lParam);
                CallWindowProcW(g_origWndProc, g_gameHwnd, WM_KEYUP, VK_ESCAPE, lParam);
            }
            return true;
        }
        if (wParam == VK_ESCAPE) {
            if (consoleOpen_) {
                consoleOpen_ = false;
                return true;
            }
            if (IsNativeMenuOpen()) {
                menuOpen_ = false;
                return false; // Let ESC close native GTA IV menu
            }
            if (g_rageScriptInitialized && !preloadStandby_.load() && !nuiMouseActive_ && !scriptMenuActive_) {
                menuOpen_ = true;
                return false; // Open default native GTA IV pause/settings menu (non-pausing + transparent)
            }
            return true;
        }
        if (wParam == VK_F8) {
            consoleOpen_ = !consoleOpen_;
            return true;
        }
        if (wParam == VK_F9) {
            ToggleNetgraph();
            return true;
        }
        if (wParam == VK_TAB && !consoleOpen_) {
            showPlayerList_ = true;
            return false;
        }
        if (consoleOpen_) {
            if (wParam == VK_ESCAPE) {
                consoleOpen_ = false;
                return true;
            }
            if (wParam == VK_UP) {
                std::lock_guard<std::mutex> lock(uiMutex_);
                if (!consoleHistory_.empty()) {
                    consoleHistoryIdx_ = std::min(consoleHistoryIdx_ + 1, static_cast<int>(consoleHistory_.size()) - 1);
                    consoleInput_ = consoleHistory_[consoleHistoryIdx_];
                }
                return true;
            }
            if (wParam == VK_DOWN) {
                std::lock_guard<std::mutex> lock(uiMutex_);
                if (consoleHistoryIdx_ > 0) {
                    consoleHistoryIdx_--;
                    consoleInput_ = consoleHistory_[consoleHistoryIdx_];
                } else {
                    consoleHistoryIdx_ = -1;
                    consoleInput_.clear();
                }
                return true;
            }
            if (wParam == VK_RETURN) {
                std::string cmd;
                {
                    std::lock_guard<std::mutex> lock(uiMutex_);
                    cmd = consoleInput_;
                    consoleInput_.clear();
                    consoleHistoryIdx_ = -1;
                    if (!cmd.empty()) {
                        if (consoleHistory_.empty() || consoleHistory_.front() != cmd) {
                            consoleHistory_.insert(consoleHistory_.begin(), cmd);
                            if (consoleHistory_.size() > 40) consoleHistory_.pop_back();
                        }
                    }
                }
                if (!cmd.empty()) {
                    if (cmd == "/stats" || cmd == "stats") {
                        g_showStats.store(!g_showStats.load());
                    } else if (cmd == "/netgraph" || cmd == "netgraph" ||
                               cmd == "/resmon" || cmd == "resmon") {
                        ToggleNetgraph();
                    } else if (cmd == "clear") {
                        std::lock_guard<std::mutex> lock(uiMutex_);
                        consoleLines_.clear();
                    } else if (cmd == "help") {
                        PushConsoleLog("Commands: help, clear, filter <text>, copy, stats, netgraph, resmon, status, reconnect, connect <ip:port>, quit");
                    } else if (cmd.rfind("filter", 0) == 0) {
                        std::string term = (cmd.size() > 7) ? cmd.substr(7) : "";
                        std::lock_guard<std::mutex> lock(uiMutex_);
                        consoleFilter_ = term;
                    } else if (cmd == "copy") {
                        std::string clip;
                        {
                            std::lock_guard<std::mutex> lock(uiMutex_);
                            for (const auto& l : consoleLines_) clip += l + "\r\n";
                        }
                        if (!clip.empty() && OpenClipboard(nullptr)) {
                            EmptyClipboard();
                            HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, clip.size() + 1);
                            if (hg) {
                                void* ptr = GlobalLock(hg);
                                if (ptr) {
                                    std::memcpy(ptr, clip.c_str(), clip.size() + 1);
                                    GlobalUnlock(hg);
                                    SetClipboardData(CF_TEXT, hg);
                                }
                            }
                            CloseClipboard();
                            PushConsoleLog("[Console] Copied logs to clipboard.");
                        }
                    } else if (onConsoleCmd_) {
                        onConsoleCmd_(cmd);
                    }
                }
                return true;
            }
            if (wParam == VK_BACK && !consoleInput_.empty()) {
                consoleInput_.pop_back();
                return true;
            }
            return true;
        }
    } else if (msg == WM_KEYUP) {
        if (wParam == VK_ESCAPE) {
            if (g_rageScriptInitialized && !preloadStandby_.load() && !nuiMouseActive_ && !scriptMenuActive_ && !consoleOpen_) {
                return false;
            }
            return true;
        }
        if (wParam == VK_TAB) {
            showPlayerList_ = false;
        }
    } else if (msg == WM_CHAR) {
        if (consoleOpen_) {
            if (wParam >= 32 && wParam < 127 && consoleInput_.size() < 120) {
                consoleInput_.push_back(static_cast<char>(wParam));
            }
            return true;
        }
    }
    return false;
}

void GTAIVAdapter::SetNetworkTelemetry(const OverlayNetTelemetry& stats) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    netTelemetry_ = stats;
}

void GTAIVAdapter::SetResmonLines(const std::vector<std::string>& lines) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    resmonLines_ = lines;
}

void GTAIVAdapter::ToggleNetgraph() {
    g_showNetgraph.store(!g_showNetgraph.load());
}

void GTAIVAdapter::SetDuiFrameFetcher(DuiFrameFetcherFn fn) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    duiFetcher_ = std::move(fn);
}

void GTAIVAdapter::SubmitDui3D(uint32_t duiId, const Vec3& pos, float wMeters, float hMeters, const Vec3& rotDeg, float alpha) {
    if (!duiId || wMeters <= 0.01f || hMeters <= 0.01f) return;
    std::lock_guard<std::mutex> lock(uiMutex_);
    duiDraws_[duiId] = Dui3DDraw{duiId, pos, wMeters, hMeters, rotDeg, alpha, UdpSocket::NowMs() + 140};
}

void GTAIVAdapter::AttachDuiToVehicle(uint32_t duiId, uint32_t carHandle, const Vec3& offset,
                                      float wMeters, float hMeters, const Vec3& rotDeg, float alpha) {
    if (!duiId || !carHandle || wMeters <= 0.01f || hMeters <= 0.01f) return;
    std::lock_guard<std::mutex> lock(uiMutex_);
    duiVehAttachments_[duiId] = DuiVehAttach{duiId, carHandle, offset, wMeters, hMeters, rotDeg, alpha};
}

void GTAIVAdapter::DetachDui(uint32_t duiId) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    duiVehAttachments_.erase(duiId);
}

void GTAIVAdapter::RemoveDuiVisual(uint32_t duiId) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    duiVehAttachments_.erase(duiId);
    duiDraws_.erase(duiId);
}

void GTAIVAdapter::ClearDuiVisuals() {
    std::lock_guard<std::mutex> lock(uiMutex_);
    duiVehAttachments_.clear();
    duiDraws_.clear();
}

void GTAIVAdapter::DeleteScriptEntity(uint8_t kind, uint32_t handle) {
    if (!handle) return;
    auto checkExists = [&](uint32_t hash) -> bool {
        auto fn = ResolveNative(hash);
        if (!fn) return false;
        uint32_t ret[4] = {};
        uint32_t args[1] = {handle};
        NativeCallContext ctx{};
        ctx.returnVal = ret;
        ctx.argCount = 1;
        ctx.args = args;
        return SafeCallNative(fn, &ctx) && ret[0] != 0;
    };
    switch (kind) {
    case 0: { // car
        if (checkExists(HASH_DOES_VEHICLE_EXIST)) {
            if (auto fnDel = ResolveNative(HASH_DELETE_CAR)) {
                InvokeNativeVoid(fnDel, reinterpret_cast<uint32_t>(&handle));
            }
        }
        break;
    }
    case 1: { // ped
        if (checkExists(HASH_DOES_CHAR_EXIST)) {
            if (auto fnDel = ResolveNative(HASH_DELETE_CHAR)) {
                InvokeNativeVoid(fnDel, reinterpret_cast<uint32_t>(&handle));
            }
        }
        break;
    }
    case 2: { // object
        if (checkExists(0x6DAB78CD)) {
            if (auto fnDel = ResolveNative(0x62FE6290)) {
                InvokeNativeVoid(fnDel, reinterpret_cast<uint32_t>(&handle));
            }
        }
        break;
    }
    case 3: { // blip
        if (checkExists(0x590A6FF4)) {
            auto fnDel = ResolveNative(0x7BBF3625);
            if (!fnDel) fnDel = ResolveNative(0x66385B6C);
            if (fnDel) InvokeNativeVoid(fnDel, handle);
        }
        break;
    }
    default:
        break;
    }
}

} // namespace fourm::client
