#include "fourm_client/nui_host.hpp"
#include "fourm_client/gtaiv_adapter.hpp"
#include "fourm/packfile.hpp"
#include "nlohmann/json.hpp"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <queue>
#include <sstream>
#include <thread>
#include <unordered_map>

namespace fs = std::filesystem;

namespace fourm::client {

namespace {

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

struct ICoreWebView2WebMessageReceivedEventArgs;
struct ICoreWebView2;
struct ICoreWebView2Controller;
struct ICoreWebView2Controller2;
struct ICoreWebView2Environment;

struct ICoreWebView2WebMessageReceivedEventHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) = 0;
};

struct ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode, LPCWSTR id) = 0;
};

struct ICoreWebView2CreateCoreWebView2ControllerCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode, ICoreWebView2Controller* createdController) = 0;
};

struct ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode, ICoreWebView2Environment* createdEnvironment) = 0;
};

struct ICoreWebView2CapturePreviewCompletedHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode) = 0;
};

struct ICoreWebView2WebMessageReceivedEventArgs : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Source(LPWSTR* source) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_WebMessageAsJson(LPWSTR* webMessageAsJson) = 0;
    virtual HRESULT STDMETHODCALLTYPE TryGetWebMessageAsString(LPWSTR* webMessageAsString) = 0;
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
    virtual HRESULT STDMETHODCALLTYPE AddScriptToExecuteOnDocumentCreated(
        LPCWSTR javaScript, ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE RemoveScriptToExecuteOnDocumentCreated(LPCWSTR id) = 0;
    virtual HRESULT STDMETHODCALLTYPE ExecuteScript(LPCWSTR javaScript, IUnknown* handler) = 0;
    virtual HRESULT STDMETHODCALLTYPE CapturePreview(int, IUnknown*, IUnknown*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Reload() = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsJson(LPCWSTR webMessageAsJson) = 0;
    virtual HRESULT STDMETHODCALLTYPE PostWebMessageAsString(LPCWSTR webMessageAsString) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_WebMessageReceived(
        ICoreWebView2WebMessageReceivedEventHandler* handler, EventRegistrationToken* token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_WebMessageReceived(EventRegistrationToken token) = 0;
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

std::string WideToUtf8(const wchar_t* s) {
    if (!s || !*s) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string out(n - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
    return out;
}

HMODULE LoadEmbeddedWebViewDll() {
    const wchar_t* bases[] = {
        L"C:\\Program Files (x86)\\Microsoft\\EdgeWebView\\Application",
        L"C:\\Program Files\\Microsoft\\EdgeWebView\\Application"
    };
    for (const wchar_t* base : bases) {
        std::error_code ec;
        if (!fs::exists(base, ec)) continue;
        for (const auto& entry : fs::directory_iterator(base, ec)) {
            if (!entry.is_directory()) continue;
            fs::path candidate = entry.path() / "EBWebView" / "x86" / "EmbeddedBrowserWebView.dll";
            if (fs::exists(candidate, ec)) {
                HMODULE mod = LoadLibraryW(candidate.c_str());
                if (mod) return mod;
            }
        }
    }
    return nullptr;
}

std::string GetMimeType(const fs::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    if (ext == ".html" || ext == ".htm") return "text/html; charset=utf-8";
    if (ext == ".js" || ext == ".mjs") return "application/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".json") return "application/json; charset=utf-8";
    if (ext == ".png") return "image/png";
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".gif") return "image/gif";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".webp") return "image/webp";
    if (ext == ".woff2") return "font/woff2";
    if (ext == ".woff") return "font/woff";
    if (ext == ".ttf") return "font/ttf";
    if (ext == ".ogg") return "audio/ogg";
    if (ext == ".mp3") return "audio/mpeg";
    if (ext == ".wav") return "audio/wav";
    return "application/octet-stream";
}

constexpr UINT WM_NUI_DISPATCH = WM_APP + 77;

const char* kNuiHostHtml = R"HTML(<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<style>
html, body {
    margin: 0; padding: 0; width: 100%; height: 100%;
    overflow: hidden; background: transparent !important;
    cursor: default;
    user-select: none !important;
    -webkit-user-select: none !important;
    outline: none !important;
}
::selection { background: transparent !important; }
body.fourm-modal-active {
    background: transparent !important;
    pointer-events: auto !important;
}
iframe {
    position: fixed; inset: 0; width: 100vw; height: 100vh;
    border: 0; background: transparent !important;
    pointer-events: none;
    display: none;
    z-index: 1;
    user-select: none !important;
    -webkit-user-select: none !important;
    outline: none !important;
}
#fourm-cursor {
    display: none !important;
}
#fourm-splash {
    position: fixed;
    inset: 0;
    background: #121316;
    display: none;
    align-items: center;
    justify-content: center;
    flex-direction: column;
    gap: 24px;
    z-index: 500;
    opacity: 1;
    transition: opacity 0.28s ease;
    pointer-events: none;
}
#fourm-splash img {
    width: clamp(190px, 28vw, 420px);
    height: auto;
    object-fit: contain;
    filter: drop-shadow(0 12px 34px rgba(249, 115, 22, 0.22));
    user-select: none;
}
#fourm-splash .splash-track {
    width: clamp(140px, 16vw, 220px);
    height: 3px;
    border-radius: 999px;
    background: rgba(255, 255, 255, 0.08);
    overflow: hidden;
    position: relative;
}
#fourm-splash .splash-bar {
    position: absolute;
    inset: 0;
    width: 42%;
    border-radius: 999px;
    background: linear-gradient(90deg, #ea580c, #f97316, #fb923c);
    animation: fourmSplashSlide 1.15s ease-in-out infinite;
}
@keyframes fourmSplashSlide {
    0% { transform: translateX(-110%); }
    100% { transform: translateX(250%); }
}
</style>
</head>
<body>
<div id="fourm-splash">
  <img src="/__fourm_logo.png" alt="FOURM">
  <div class="splash-track"><div class="splash-bar"></div></div>
</div>
<svg id="fourm-cursor" viewBox="0 0 24 24" fill="none">
  <path d="M4 2L20 12L12.5 14L9 21L4 2Z" fill="#ffffff" stroke="#0b0e14" stroke-width="1.8" stroke-linejoin="round"/>
</svg>
<script>
window.__fourmFrames = {};
window.__fourmFrameLoaded = {};
window.__fourmFrameQueues = {};
window.__fourmHudNames = {
    hud: true, cosmo_hud: true, fh4speed: true, chat: true,
    audio: true, esx_hifi: true, pw_voicechat: true, screen: true, theater: true, voicechat: true,
    notify: true, channelfeed: true, screentext: true, nyam_crosshair: true,
    '-ExM-Release-NUI-Announce-system': true
};
window.__fourmActiveModal = null;
window.__fourmHasFocus = false;
window.__fourmHasKeyboard = false;
window.__fourmHasCursor = false;
window.__fourmFocusOwner = '';
window.__fourmSetFrameMode = function(name) {
    var f = window.__fourmFrames[name];
    if (!f) return;
    var active = window.__fourmHasFocus && window.__fourmFocusOwner === name;
    f.style.zIndex = active ? '120' : (window.__fourmHudNames[name] ? '10' : '1');
    f.style.pointerEvents = active && window.__fourmHasCursor ? 'auto' : 'none';
    if (active) f.style.display = 'block';
    else if (!window.__fourmHudNames[name]) f.style.display = 'none';
};
window.__fourmFocusFrame = function(name) {
    var f = window.__fourmFrames[name];
    if (!window.__fourmHasKeyboard || !f || !window.__fourmFrameLoaded[name]) return;
    try { if (window.getSelection) window.getSelection().removeAllRanges(); } catch (e) {}
    try {
        f.focus();
        if (f.contentWindow) f.contentWindow.focus();
        if (f.contentDocument) {
            var inp = f.contentDocument.querySelector('input:not([type="hidden"]):not([disabled]), textarea:not([disabled])');
            if (inp && inp.offsetParent !== null) inp.focus();
        }
    } catch (e) {}
};
window.__fourmSetFocus = function(owner, focused, keyboard, cursor) {
    try { if (window.getSelection) window.getSelection().removeAllRanges(); } catch (e) {}
    var previous = window.__fourmFocusOwner;
    var next = focused ? (owner || '') : '';
    keyboard = !!next && !!keyboard;
    cursor = !!next && !!cursor;
    if (previous === next && window.__fourmHasKeyboard === keyboard && window.__fourmHasCursor === cursor) return;
    var moveKeyboard = keyboard && (!window.__fourmHasKeyboard || previous !== next);
    window.__fourmFocusOwner = next;
    window.__fourmHasFocus = !!next;
    window.__fourmHasKeyboard = keyboard;
    window.__fourmHasCursor = cursor;
    window.__fourmActiveModal = next || null;
    document.body.classList.toggle('fourm-modal-active', !!next);
    if (previous) window.__fourmSetFrameMode(previous);
    if (next) {
        window.__fourmSetFrameMode(next);
        if (moveKeyboard) window.__fourmFocusFrame(next);
    }
};
window.__fourmHideSplashSoon = function(immediate) {
    var sp = document.getElementById('fourm-splash');
    if (!sp) return;
    if (window.__fourmSplashTimer) {
        clearTimeout(window.__fourmSplashTimer);
        window.__fourmSplashTimer = null;
    }
    if (immediate) {
        sp.style.opacity = '0';
        sp.style.display = 'none';
        return;
    }
    window.__fourmSplashTimer = setTimeout(function() {
        sp.style.opacity = '0';
        setTimeout(function() {
            if (sp.style.opacity === '0') sp.style.display = 'none';
        }, 300);
    }, 120);
};
window.__fourmAddFrame = function(resName, url) {
    if (resName === '__fourm_launcher') {
        var sp = document.getElementById('fourm-splash');
        if (sp) {
            if (window.__fourmSplashTimer) { clearTimeout(window.__fourmSplashTimer); window.__fourmSplashTimer = null; }
            sp.style.display = 'flex';
            sp.style.opacity = '1';
        }
    }
    if (window.__fourmFrames[resName]) {
        window.__fourmFrameLoaded[resName] = false;
        window.__fourmFrames[resName].src = url;
        return;
    }
    var f = document.createElement('iframe');
    f.id = 'nui-' + resName;
    f.setAttribute('allowtransparency', 'true');
    window.__fourmFrames[resName] = f;
    window.__fourmSetFrameMode(resName);
    if (window.__fourmHudNames[resName] && window.__fourmFrameQueues[resName]) f.style.display = 'block';
    f.onload = function() {
        window.__fourmFrameLoaded[resName] = true;
        var q = window.__fourmFrameQueues[resName];
        if (q && q.length && f.contentWindow) {
            for (var i = 0; i < q.length; i++) f.contentWindow.postMessage(q[i], '*');
            window.__fourmFrameQueues[resName] = [];
        }
        if (resName === window.__fourmFocusOwner) window.__fourmFocusFrame(resName);
        if (resName === '__fourm_launcher') window.__fourmHideSplashSoon(false);
        try {
            if (window.chrome && window.chrome.webview) {
                window.chrome.webview.postMessage(JSON.stringify({ __fourm_frame_loaded: resName, url: url }));
            }
        } catch (e) {}
    };
    f.src = url;
    document.body.appendChild(f);
};
window.__fourmRemoveFrame = function(resName) {
    if (resName === '__fourm_launcher') window.__fourmHideSplashSoon(true);
    var f = window.__fourmFrames[resName];
    if (f) {
        if (f.parentNode) f.parentNode.removeChild(f);
        delete window.__fourmFrames[resName];
    }
    delete window.__fourmFrameLoaded[resName];
    delete window.__fourmFrameQueues[resName];
    if (window.__fourmFocusOwner === resName) {
        window.__fourmSetFocus('', false, false, false);
    }
};
window.__fourmClearResourceFrames = function() {
    Object.keys(window.__fourmFrames).forEach(function(k) {
        if (k !== '__fourm_launcher') {
            window.__fourmRemoveFrame(k);
        }
    });
};
if (window.chrome && window.chrome.webview) {
    window.chrome.webview.addEventListener('message', function(ev) {
        var d = ev.data;
        if (!d) return;
        if (d.__fourm_focus !== undefined) {
            window.__fourmSetFocus(d.owner, !!d.__fourm_focus, d.keyboard, d.cursor);
            return;
        }
        if (d.__fourm_target === undefined) return;
        var target = d.__fourm_target;
        var payload = d.payload;
        if (target === '__fourm_reply') {
            var resolve = window.__fourmReplies && window.__fourmReplies.get(payload.id);
            if (resolve) resolve(payload.data);
            return;
        }
        if (!target) {
            Object.keys(window.__fourmFrames).forEach(function(k) {
                var f = window.__fourmFrames[k];
                if (window.__fourmFrameLoaded[k] && f.contentWindow) f.contentWindow.postMessage(payload, '*');
            });
            return;
        }
        var frame = window.__fourmFrames[target];
        if (frame && window.__fourmHudNames[target] && target !== window.__fourmFocusOwner) {
            frame.style.display = 'block';
        }
        if (frame && window.__fourmFrameLoaded[target] && frame.contentWindow) {
            frame.contentWindow.postMessage(payload, '*');
        } else {
            if (!window.__fourmFrameQueues[target]) window.__fourmFrameQueues[target] = [];
            if (window.__fourmFrameQueues[target].length < 256) window.__fourmFrameQueues[target].push(payload);
        }
    });
    window.chrome.webview.postMessage(JSON.stringify({ __fourm_ready: true }));
}
</script>
</body>
</html>)HTML";

const wchar_t* kNuiBridgeJs = LR"JS(
(function() {
    if (window.__fourmNuiHooked) return;
    window.__fourmNuiHooked = true;

    function postToHost(obj) {
        // The native WebMessageReceived handler belongs to the top document.
        // All resource frames are served from the host's loopback origin.
        var wv = window.top.chrome && window.top.chrome.webview;
        if (!wv) throw new Error('FourM WebView bridge unavailable');
        wv.postMessage(JSON.stringify(obj));
    }

    function dispatchNuiCallback(url, bodyStr) {
        try {
            var u = new URL(url, window.location.href);
            if (u.protocol === 'http:' || u.protocol === 'https:') {
                var host = u.hostname.replace(/^cfx-nui-/, '');
                var path = u.pathname.replace(/^\/+/, '');
                if (host && path && host !== '127.0.0.1' && host !== 'localhost') {
                    if (host === "login" && window.location.pathname.split("/")[1] !== "login") throw new Error("Invalid login frame");
                    var parent = window.top;
                    var pending = parent.__fourmReplies || (parent.__fourmReplies = new Map());
                    var id = parent.__fourmNextRequest = ((parent.__fourmNextRequest || 0) % 2147483646) + 1;
                    var reply = new Promise(function(resolve) {
                        function finish(data) {
                            clearTimeout(timer);
                            pending.delete(id);
                            resolve(data);
                        }
                        // Older handlers use fire-and-forget and never call cb.
                        var timer = setTimeout(function() { finish({queued:true}); }, 5000);
                        pending.set(id, finish);
                    });
                    postToHost({
                        request: id,
                        __fourm_cb: path,
                        res: host,
                        body: bodyStr || '{}'
                    });
                    return reply;
                }
            }
        } catch (e) { throw e; }
        return false;
    }

    var origFetch = window.fetch;
    window.fetch = function(input, init) {
        var url = (typeof input === 'string') ? input : (input && input.url ? input.url : '');
        var bodyStr = (init && init.body) ? String(init.body) : '{}';
        var queued;
        try { queued = dispatchNuiCallback(url, bodyStr); }
        catch (err) { return Promise.reject(err); }
        if (queued) {
            return queued.then(function(data) {
                return new Response(JSON.stringify(data), {
                    status: 200, headers: { 'Content-Type': 'application/json' }
                });
            });
        }
        return origFetch.apply(this, arguments);
    };

    var OrigXHR = window.XMLHttpRequest;
    window.XMLHttpRequest = function() {
        var xhr = new OrigXHR();
        var _url = '';
        var origOpen = xhr.open;
        var origSend = xhr.send;
        xhr.open = function(method, url) {
            _url = url;
            return origOpen.apply(xhr, arguments);
        };
        xhr.send = function(body) {
            var reply = dispatchNuiCallback(_url, body ? String(body) : '{}');
            if (reply) {
                var cancelled = false;
                xhr.abort = function() { cancelled = true; xhr.dispatchEvent(new Event('abort')); };
                reply.then(function(data) {
                    if (cancelled) return;
                    var text = JSON.stringify(data);
                    Object.defineProperties(xhr, {
                        readyState: { value: 4 }, status: { value: 200 }, statusText: { value: 'OK' },
                        responseText: { value: text }, response: { value: xhr.responseType === 'json' ? data : text }
                    });
                    xhr.getAllResponseHeaders = function() { return 'Content-Type: application/json\r\n'; };
                    xhr.getResponseHeader = function(name) { return name.toLowerCase() === 'content-type' ? 'application/json' : null; };
                    ['readystatechange', 'load', 'loadend'].forEach(function(name) { xhr.dispatchEvent(new Event(name)); });
                });
                return;
            }
            return origSend.apply(xhr, arguments);
        };
        return xhr;
    };
})();
)JS";

} // namespace

struct NuiHost::Impl {
    HWND gameHwnd = nullptr;
    HWND overlayHwnd = nullptr;
    CallbackHandler onCallback;
    FrameLoadedHandler onFrameLoaded;
    std::thread uiThread;
    std::thread httpThread;
    SOCKET httpSock = INVALID_SOCKET;
    uint16_t httpPort = 0;
    std::string cacheDir;
    std::mutex cacheMutex;

    std::atomic<bool> nativeMenuOpen{false};
    std::atomic<bool> running{false};
    std::atomic<bool> ready{false};
    std::atomic<bool> hasFocus{false};
    std::atomic<bool> hasCursor{false};
    std::string focusOwner; // Accessed on the WebView thread.
    int cursorAdjust = 0;

    std::mutex qMutex;
    struct PendingMsg {
        int kind = 0; // 0=loadPage, 1=postMsg, 2=setFocus, 3=syncBounds, 4=removePage, 5=clearPages, 6=createDui, 7=setDuiUrl, 8=destroyDui, 9=sendDuiMsg, 10=clearDuis
        std::string resName;
        std::string data;
        bool focus = false;
        bool cursor = false;
        uint32_t duiId = 0;
        int w = 0;
        int h = 0;
    };
    std::queue<PendingMsg> queue;

    struct DuiPixelBuffer {
        uint64_t revision = 0;
        int w = 0;
        int h = 0;
        std::vector<uint32_t> argb;
    };
    struct DuiInstance {
        uint32_t id = 0;
        int w = 512;
        int h = 512;
        std::string resName;
        std::string url;
        HWND hwnd = nullptr;
        ICoreWebView2Controller* controller = nullptr;
        ICoreWebView2* webview = nullptr;
        bool loaded = false;
        bool captureInFlight = false;
        std::vector<std::string> pendingMsgs;
        std::mutex pixelMutex;
        DuiPixelBuffer latest;
    };
    std::mutex duiMapMutex;
    std::unordered_map<uint32_t, std::shared_ptr<DuiInstance>> duis;
    std::atomic<uint32_t> nextDuiId{1};
    bool duiTimerActive = false;

    std::string ResolveResourceUrl(const std::string& resName, const std::string& urlOrPath) const {
        if (urlOrPath.rfind("http://", 0) == 0 || urlOrPath.rfind("https://", 0) == 0 ||
            urlOrPath.rfind("data:", 0) == 0) {
            return urlOrPath;
        }
        std::string rel = urlOrPath;
        std::replace(rel.begin(), rel.end(), '\\', '/');
        while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
        return "http://127.0.0.1:" + std::to_string(httpPort) + "/" + resName + "/" + rel;
    }

    void CaptureAllDuis();

    ICoreWebView2Environment* env = nullptr;
    ICoreWebView2Controller* controller = nullptr;
    ICoreWebView2* webview = nullptr;
    bool hostPageReady = false;
    std::vector<std::pair<std::string, std::string>> pendingPages;
    std::vector<std::pair<std::string, std::string>> pendingMessages;

    int lastX = -1, lastY = -1, lastW = -1, lastH = -1;
    bool lastFgVisible = true;

    void StartHttpAssetServer() {
        httpSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (httpSock == INVALID_SOCKET) return;

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (bind(httpSock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || listen(httpSock, 32) != 0) {
            closesocket(httpSock);
            httpSock = INVALID_SOCKET;
            return;
        }
        int len = sizeof(addr);
        if (getsockname(httpSock, reinterpret_cast<sockaddr*>(&addr), &len) == 0) {
            httpPort = ntohs(addr.sin_port);
        }
        GTAIVAdapter::Log("[NUI] Local HTTP asset server listening on http://127.0.0.1:" + std::to_string(httpPort) + "/");

        httpThread = std::thread([this]() {
            while (running.load()) {
                SOCKET c = accept(httpSock, nullptr, nullptr);
                if (c == INVALID_SOCKET) break;

                char reqBuf[4096] = {};
                int r = recv(c, reqBuf, sizeof(reqBuf) - 1, 0);
                if (r > 0) {
                    std::istringstream iss(std::string(reqBuf, r));
                    std::string method, rawPath;
                    iss >> method >> rawPath;

                    auto qPos = rawPath.find('?');
                    std::string path = (qPos != std::string::npos) ? rawPath.substr(0, qPos) : rawPath;

                    std::string status = "200 OK";
                    std::string mime = "text/plain; charset=utf-8";
                    std::string respBody;

                    if (path == "/host.html" || path == "/") {
                        mime = "text/html; charset=utf-8";
                        respBody = kNuiHostHtml;
                    } else if (path == "/__fourm_logo.png") {
                        std::vector<uint8_t> logoBytes;
                        if (GTAIVAdapter::GetEmbeddedLogoPng(logoBytes) && !logoBytes.empty()) {
                            mime = "image/png";
                            respBody.assign(reinterpret_cast<const char*>(logoBytes.data()), logoBytes.size());
                        } else {
                            status = "404 Not Found";
                            respBody = "Not Found";
                        }
                    } else if (path == "/game/ui/jquery.js") {
                        std::string rootDir;
                        {
                            std::lock_guard<std::mutex> lk(cacheMutex);
                            rootDir = cacheDir;
                        }
                        fs::path jqPath = fs::path(rootDir) / "voicechat" / "html" / "dependencies" / "jquery-3.6.0.min.js";
                        std::ifstream f(jqPath, std::ios::binary);
                        if (f.is_open()) {
                            mime = "application/javascript; charset=utf-8";
                            respBody.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                        } else {
                            status = "404 Not Found";
                            respBody = "Not Found";
                            GTAIVAdapter::Log("[NUI] HTTP 404: " + path + " (cacheDir=" + rootDir + ")");
                        }
                    } else if (path.size() > 1 && path.find("..") == std::string::npos) {
                        std::string rel = path.substr(1);
                        std::string rootDir;
                        {
                            std::lock_guard<std::mutex> lk(cacheMutex);
                            rootDir = cacheDir;
                        }
                        fs::path full = fs::path(rootDir) / rel;
                        bool loadedFromPack = false;
                        // Serve HTML/CSS/JS/assets directly from encrypted FPK1 packs in memory first.
                        auto slashPos = rel.find('/');
                        if (slashPos != std::string::npos) {
                            std::string resName = rel.substr(0, slashPos);
                            std::string innerRel = rel.substr(slashPos + 1);
                            std::replace(innerRel.begin(), innerRel.end(), '\\', '/');
                            fs::path packPath = fs::path(rootDir) / "packs" / (resName + ".fpack");
                            std::error_code pec;
                            if (fs::is_regular_file(packPath, pec)) {
                                std::vector<fourm::pack::PackInputEntry> pEntries;
                                if (fourm::pack::ReadEncryptedPack(packPath, resName, pEntries)) {
                                    for (auto& pe : pEntries) {
                                        std::string norm = pe.relPath;
                                        std::replace(norm.begin(), norm.end(), '\\', '/');
                                        if (norm == innerRel) {
                                            mime = GetMimeType(full);
                                            respBody = std::move(pe.data);
                                            loadedFromPack = true;
                                            break;
                                        }
                                    }
                                }
                            }
                        }
                        std::ifstream f;
                        if (!loadedFromPack) f.open(full, std::ios::binary);
                        if (loadedFromPack || f.is_open()) {
                            if (!loadedFromPack) {
                                mime = GetMimeType(full);
                                respBody.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                            }
                            if (mime == "text/html; charset=utf-8") {
                                const std::string basePrefix = "http://127.0.0.1:" + std::to_string(httpPort) + "/";
                                size_t pos = 0;
                                while ((pos = respBody.find("nui://", pos)) != std::string::npos) {
                                    respBody.replace(pos, 6, basePrefix);
                                    pos += basePrefix.size();
                                }
                                const std::string jqCdn = "https://code.jquery.com/jquery-3.6.0.min.js";
                                const std::string jqLocal = basePrefix + "game/ui/jquery.js";
                                pos = 0;
                                while ((pos = respBody.find(jqCdn, pos)) != std::string::npos) {
                                    respBody.replace(pos, jqCdn.size(), jqLocal);
                                    pos += jqLocal.size();
                                }
                            }
                        } else {
                            status = "404 Not Found";
                            respBody = "Not Found";
                            GTAIVAdapter::Log("[NUI] HTTP 404: " + path + " (cacheDir=" + rootDir + ")");
                        }
                    } else {
                        status = "400 Bad Request";
                        respBody = "Bad Request";
                    }

                    std::ostringstream hdr;
                    hdr << "HTTP/1.1 " << status << "\r\n"
                        << "Content-Type: " << mime << "\r\n"
                        << "Access-Control-Allow-Origin: *\r\n"
                        << "Cache-Control: no-cache\r\n"
                        << "Content-Length: " << respBody.size() << "\r\n"
                        << "Connection: close\r\n\r\n";
                    std::string hdrStr = hdr.str();
                    send(c, hdrStr.data(), static_cast<int>(hdrStr.size()), 0);
                    size_t sent = 0;
                    while (sent < respBody.size()) {
                        int chunk = static_cast<int>(std::min<size_t>(respBody.size() - sent, 32768));
                        int sr = send(c, respBody.data() + sent, chunk, 0);
                        if (sr <= 0) break;
                        sent += static_cast<size_t>(sr);
                    }
                }
                closesocket(c);
            }
        });
    }

    void StopHttpAssetServer() {
        if (httpSock != INVALID_SOCKET) {
            closesocket(httpSock);
            httpSock = INVALID_SOCKET;
        }
        if (httpThread.joinable()) httpThread.join();
    }

    void Enqueue(PendingMsg m) {
        {
            std::lock_guard<std::mutex> lk(qMutex);
            queue.push(std::move(m));
        }
        if (overlayHwnd) PostMessageW(overlayHwnd, WM_NUI_DISPATCH, 0, 0);
    }

    void SendFocusState() {
        if (!webview || !hostPageReady) return;
        nlohmann::json msg = { {"__fourm_focus", (hasFocus.load() || hasCursor.load())}, {"owner", focusOwner}, {"keyboard", hasFocus.load()}, {"cursor", hasCursor.load()} };
        std::wstring data = Utf8ToWide(msg.dump());
        webview->PostWebMessageAsJson(data.c_str());
    }

    bool OwnsForeground() const {
        HWND fg = GetForegroundWindow();
        if (!fg) return false;
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        HWND gameRoot = gameHwnd ? GetAncestor(gameHwnd, GA_ROOT) : nullptr;
        return fg == gameHwnd || fg == overlayHwnd || (gameRoot && fg == gameRoot) || pid == GetCurrentProcessId();
    }

    void ApplyFocusState(bool moveKeyboard = true) {
        if (!overlayHwnd) return;
        if (!OwnsForeground() || !gameHwnd || IsIconic(gameHwnd) || nativeMenuOpen.load()) {
            SendFocusState();
            return;
        }
        const bool keyboard = hasFocus.load();
        const bool cursor = hasCursor.load();
        LONG ex = GetWindowLongW(overlayHwnd, GWL_EXSTYLE);
        if (cursor) ex &= ~WS_EX_TRANSPARENT;
        else ex |= WS_EX_TRANSPARENT;
        if (keyboard) ex &= ~WS_EX_NOACTIVATE;
        else ex |= WS_EX_NOACTIVATE;
        SetWindowLongW(overlayHwnd, GWL_EXSTYLE, ex);

        if (controller) {
            ICoreWebView2Controller2* ctrl2 = nullptr;
            if (SUCCEEDED(controller->QueryInterface(IID_ICoreWebView2Controller2_Local, reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                ctrl2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{static_cast<BYTE>(cursor ? 2 : 0), 0, 0, 0});
                ctrl2->Release();
            }
        }
        HWND gameRoot = gameHwnd ? GetAncestor(gameHwnd, GA_ROOT) : nullptr;
        bool rootTopmost = gameRoot && ((GetWindowLongW(gameRoot, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
        HWND insertAfter = rootTopmost ? HWND_TOPMOST : HWND_TOP;
        SetWindowPos(overlayHwnd, insertAfter, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        ShowWindow(overlayHwnd, SW_SHOWNOACTIVATE);
        if (cursor) {
            ClipCursor(nullptr);
            if (!cursorAdjust) {
                do { ++cursorAdjust; } while (ShowCursor(TRUE) < 0 && cursorAdjust < 8);
            }
            SetCursor(LoadCursorA(nullptr, IDC_ARROW));
        } else {
            while (cursorAdjust > 0) { ShowCursor(FALSE); --cursorAdjust; }
        }
        if (keyboard && moveKeyboard && OwnsForeground()) {
            SetForegroundWindow(overlayHwnd);
            ::SetFocus(overlayHwnd);
            if (controller) controller->MoveFocus(0);
        } else if (!keyboard && gameHwnd && OwnsForeground()) {
            HWND curFocus = ::GetFocus();
            if (curFocus && (curFocus == overlayHwnd || IsChild(overlayHwnd, curFocus))) {
                ::SetFocus(nullptr);
            }
            PostMessageW(gameHwnd, WM_APP + 78, 0, 0);
        }
        SendFocusState();
        GTAIVAdapter::Log("[NUI] Focus=" + std::to_string(keyboard) + " Cursor=" + std::to_string(cursor) +
                          " owner=" + (focusOwner.empty() ? std::string("<none>") : focusOwner));
    }

    void UpdateOverlayRect() {
        if (!gameHwnd || !overlayHwnd || !IsWindow(gameHwnd)) return;

        HWND fg = GetForegroundWindow();
        DWORD fgPid = 0;
        if (fg) GetWindowThreadProcessId(fg, &fgPid);
        HWND gameRoot = GetAncestor(gameHwnd, GA_ROOT);
        bool fgOurs = (fg != nullptr && fgPid == GetCurrentProcessId()) ||
                      (fg == gameHwnd || fg == overlayHwnd ||
                       (gameRoot && (fg == gameRoot || IsChild(gameRoot, fg))) ||
                       (overlayHwnd && (IsChild(overlayHwnd, fg) || GetAncestor(fg, GA_ROOT) == overlayHwnd)));
        bool gameActive = !IsIconic(gameHwnd) && IsWindowVisible(gameHwnd) && (!gameRoot || !IsIconic(gameRoot)) && fgOurs;
        static uint64_t s_restoredAtMs = 0;
        if (!gameActive || nativeMenuOpen.load()) {
            if (lastFgVisible) {
                lastFgVisible = false;
                s_restoredAtMs = 0;
                if (controller) controller->put_IsVisible(FALSE);
                while (cursorAdjust > 0) { ShowCursor(FALSE); --cursorAdjust; }
                ShowWindow(overlayHwnd, SW_HIDE);
            }
            return;
        }

        RECT rc{};
        GetClientRect(gameHwnd, &rc);
        POINT tl{rc.left, rc.top};
        POINT br{rc.right, rc.bottom};
        ClientToScreen(gameHwnd, &tl);
        ClientToScreen(gameHwnd, &br);
        int w = br.x - tl.x;
        int h = br.y - tl.y;
        if (w <= 0 || h <= 0) return;

        bool restoredFromInactive = !lastFgVisible;
        if (restoredFromInactive) {
            uint64_t nowMs = GetTickCount64();
            if (s_restoredAtMs == 0) {
                s_restoredAtMs = nowMs;
                return;
            }
            if (nowMs - s_restoredAtMs < 180) {
                return;
            }
            lastFgVisible = true;
            lastW = -1;
            if (controller) controller->put_IsVisible(TRUE);
            if (hasFocus.load() || hasCursor.load()) {
                ApplyFocusState(hasFocus.load());
            } else {
                ShowWindow(overlayHwnd, SW_SHOWNOACTIVATE);
            }
        } else {
            s_restoredAtMs = 0;
        }
        if (controller && tl.x == lastX && tl.y == lastY && w == lastW && h == lastH) {
            return;
        }
        if (controller) {
            lastX = tl.x; lastY = tl.y; lastW = w; lastH = h;
        }

        bool rootTopmost = gameRoot && ((GetWindowLongW(gameRoot, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
        ShowWindow(overlayHwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(overlayHwnd, rootTopmost ? HWND_TOPMOST : HWND_TOP, tl.x, tl.y, w, h,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (controller) {
            RECT bounds{0, 0, w, h};
            controller->put_Bounds(bounds);
            controller->put_IsVisible(TRUE);
        }
    }
};

namespace {

template <typename Fn>
class ComHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
public:
    explicit ComHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override {
        *ppv = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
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
class CtrlHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
public:
    explicit CtrlHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override {
        *ppv = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* ctrl) override {
        fn_(hr, ctrl);
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    Fn fn_;
};

struct ICoreWebView2PermissionRequestedEventArgs : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE get_Uri(LPWSTR* uri) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_PermissionKind(int* permissionKind) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsUserInitiated(BOOL* isUserInitiated) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_State(int* state) = 0;
    virtual HRESULT STDMETHODCALLTYPE put_State(int state) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeferral(IUnknown** deferral) = 0;
};

struct ICoreWebView2PermissionRequestedEventHandler : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2PermissionRequestedEventArgs* args) = 0;
};

class PermissionHandler final : public ICoreWebView2PermissionRequestedEventHandler {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override {
        *ppv = static_cast<ICoreWebView2PermissionRequestedEventHandler*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (!r) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) override {
        if (!args) return S_OK;
        int kind = 0;
        if (SUCCEEDED(args->get_PermissionKind(&kind)) && kind == 1 /* MICROPHONE */) {
            LPWSTR uriW = nullptr;
            if (SUCCEEDED(args->get_Uri(&uriW)) && uriW) {
                std::wstring u(uriW);
                CoTaskMemFree(uriW);
                if (u.rfind(L"http://127.0.0.1:", 0) == 0 || u.rfind(L"http://localhost:", 0) == 0) {
                    args->put_State(1 /* ALLOW */);
                    GTAIVAdapter::Log("[NUI] Auto-allowed microphone permission for local NUI origin");
                }
            }
        }
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
};

template <typename Fn>
class MsgHandler final : public ICoreWebView2WebMessageReceivedEventHandler {
public:
    explicit MsgHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override {
        *ppv = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        fn_(sender, args);
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    Fn fn_;
};

template <typename Fn>
class CaptureHandler final : public ICoreWebView2CapturePreviewCompletedHandler {
public:
    explicit CaptureHandler(Fn fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** ppv) override {
        *ppv = this;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++ref_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT errorCode) override {
        fn_(errorCode);
        return S_OK;
    }
private:
    std::atomic<ULONG> ref_{1};
    Fn fn_;
};

static bool DecodeIStreamPngToArgb(IStream* stream, int& outW, int& outH, std::vector<uint32_t>& outArgb) {
    if (!stream) return false;
    LARGE_INTEGER zero{};
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    Gdiplus::Bitmap* bmp = Gdiplus::Bitmap::FromStream(stream, FALSE);
    bool ok = false;
    if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
        UINT w = bmp->GetWidth();
        UINT h = bmp->GetHeight();
        if (w > 0 && h > 0 && w <= 2048 && h <= 2048) {
            Gdiplus::Rect rc(0, 0, static_cast<INT>(w), static_cast<INT>(h));
            Gdiplus::BitmapData bd{};
            if (bmp->LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
                outW = static_cast<int>(w);
                outH = static_cast<int>(h);
                outArgb.resize(static_cast<size_t>(w) * h);
                for (UINT y = 0; y < h; ++y) {
                    const uint32_t* src = reinterpret_cast<const uint32_t*>(
                        static_cast<const uint8_t*>(bd.Scan0) + y * bd.Stride);
                    std::memcpy(outArgb.data() + static_cast<size_t>(y) * w, src, static_cast<size_t>(w) * 4);
                }
                bmp->UnlockBits(&bd);
                ok = true;
            }
        }
    }
    delete bmp;
    return ok;
}

} // namespace (temp pause)
void NuiHost::Impl::CaptureAllDuis() {
    std::vector<std::shared_ptr<DuiInstance>> snap;
    {
        std::lock_guard<std::mutex> lk(duiMapMutex);
        snap.reserve(duis.size());
        for (const auto& [did, inst] : duis) snap.push_back(inst);
    }
    for (auto& d : snap) {
        if (!d->webview || d->captureInFlight) continue;
        IStream* stream = nullptr;
        if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) || !stream) continue;
        d->captureInFlight = true;
        std::weak_ptr<DuiInstance> weakD = d;
        auto* handler = new CaptureHandler([weakD, stream](HRESULT hr) {
            auto locked = weakD.lock();
            if (locked) {
                if (SUCCEEDED(hr)) {
                    int w = 0, h = 0;
                    std::vector<uint32_t> argb;
                    if (DecodeIStreamPngToArgb(stream, w, h, argb)) {
                        std::lock_guard<std::mutex> plk(locked->pixelMutex);
                        locked->latest.w = w;
                        locked->latest.h = h;
                        locked->latest.argb = std::move(argb);
                        ++locked->latest.revision;
                    }
                }
                locked->captureInFlight = false;
            }
            stream->Release();
        });
        HRESULT chr = d->webview->CapturePreview(0, stream, handler);
        handler->Release();
        if (FAILED(chr)) {
            d->captureInFlight = false;
            stream->Release();
        }
    }
}
namespace {

LRESULT CALLBACK NuiOverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* impl = reinterpret_cast<NuiHost::Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (msg == WM_NCHITTEST && impl) {
        if (!impl->hasCursor.load()) {
            return HTTRANSPARENT;
        }
        return HTCLIENT;
    }
    if (msg == WM_TIMER && wParam == 1 && impl) {
        impl->UpdateOverlayRect();
        return 0;
    }
    if (msg == WM_TIMER && wParam == 2 && impl) {
        impl->CaptureAllDuis();
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE && impl) {
        return impl->hasFocus.load() && impl->hasCursor.load() ? MA_ACTIVATE : MA_NOACTIVATE;
    }
    if (msg == WM_SETCURSOR && impl && impl->hasCursor.load()) {
        SetCursor(LoadCursorA(nullptr, IDC_ARROW));
        return TRUE;
    }
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_NUI_DISPATCH && impl) {
        std::queue<NuiHost::Impl::PendingMsg> localQ;
        {
            std::lock_guard<std::mutex> lk(impl->qMutex);
            std::swap(localQ, impl->queue);
        }
        while (!localQ.empty()) {
            auto m = std::move(localQ.front());
            localQ.pop();
            if (m.kind == 0) {
                std::string fullUrl = (m.data.rfind("http://", 0) == 0 || m.data.rfind("https://", 0) == 0)
                    ? m.data
                    : ("http://127.0.0.1:" + std::to_string(impl->httpPort) + "/" + m.resName + "/" + m.data);
                if (impl->webview && impl->hostPageReady && impl->httpPort != 0) {
                    std::string js = "window.__fourmAddFrame && window.__fourmAddFrame(" +
                                     nlohmann::json(m.resName).dump() + ", " +
                                     nlohmann::json(fullUrl).dump() + ");";
                    std::wstring wjs = Utf8ToWide(js);
                    impl->webview->ExecuteScript(wjs.c_str(), nullptr);
                } else {
                    impl->pendingPages.push_back({m.resName, m.data});
                }
            } else if (m.kind == 4) {
                if (impl->webview && impl->hostPageReady) {
                    std::string js = "window.__fourmRemoveFrame && window.__fourmRemoveFrame(" +
                                     nlohmann::json(m.resName).dump() + ");";
                    std::wstring wjs = Utf8ToWide(js);
                    impl->webview->ExecuteScript(wjs.c_str(), nullptr);
                } else {
                    std::erase_if(impl->pendingPages, [&](const auto& p) { return p.first == m.resName; });
                }
            } else if (m.kind == 5) {
                if (impl->webview && impl->hostPageReady) {
                    impl->webview->ExecuteScript(L"window.__fourmClearResourceFrames && window.__fourmClearResourceFrames();", nullptr);
                }
                std::erase_if(impl->pendingPages, [](const auto& p) { return p.first != "__fourm_launcher"; });
                std::erase_if(impl->pendingMessages, [](const auto& m2) { return m2.first != "__fourm_launcher"; });
            } else if (m.kind == 1) {
                if (impl->webview && impl->hostPageReady) {
                    try {
                        nlohmann::json envMsg = {
                            {"__fourm_target", m.resName},
                            {"payload", nlohmann::json::parse(m.data)}
                        };
                        std::wstring wmsg = Utf8ToWide(envMsg.dump());
                        impl->webview->PostWebMessageAsJson(wmsg.c_str());
                    } catch (...) {}
                } else {
                    impl->pendingMessages.push_back({m.resName, m.data});
                }
            } else if (m.kind == 2) {
                bool moveKeyboard = !impl->hasFocus.load() && m.focus;
                bool changed = impl->hasFocus.load() != m.focus || impl->hasCursor.load() != m.cursor;
                bool ownerChanged = impl->focusOwner != m.resName;
                impl->hasFocus.store(m.focus);
                impl->hasCursor.store(m.cursor);
                impl->focusOwner = m.resName;
                if (changed) impl->ApplyFocusState(moveKeyboard);
                else if (ownerChanged) impl->SendFocusState();
            } else if (m.kind == 3) {
                impl->UpdateOverlayRect();
            } else if (m.kind == 6) {
                if (!impl->env) continue;
                std::shared_ptr<NuiHost::Impl::DuiInstance> inst;
                {
                    std::lock_guard<std::mutex> dlk(impl->duiMapMutex);
                    auto dit = impl->duis.find(m.duiId);
                    if (dit != impl->duis.end()) inst = dit->second;
                }
                if (!inst) continue;
                inst->hwnd = CreateWindowExW(
                    WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                    L"FourMNuiOverlayClass", L"FourMDUI",
                    WS_POPUP,
                    -32000, -32000, inst->w, inst->h,
                    nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                if (inst->hwnd) {
                    SetLayeredWindowAttributes(inst->hwnd, 0, 255, LWA_ALPHA);
                    ShowWindow(inst->hwnd, SW_SHOWNOACTIVATE);
                    std::weak_ptr<NuiHost::Impl::DuiInstance> weakInst = inst;
                    auto* ctrlH = new CtrlHandler([impl, weakInst](HRESULT chr, ICoreWebView2Controller* ctrl) {
                        auto locked = weakInst.lock();
                        if (!locked || FAILED(chr) || !ctrl) return;
                        locked->controller = ctrl;
                        locked->controller->AddRef();
                        RECT rc{0, 0, locked->w, locked->h};
                        ctrl->put_Bounds(rc);
                        ctrl->put_IsVisible(TRUE);
                        ICoreWebView2Controller2* c2 = nullptr;
                        if (SUCCEEDED(ctrl->QueryInterface(IID_ICoreWebView2Controller2_Local, reinterpret_cast<void**>(&c2))) && c2) {
                            c2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{0, 0, 0, 0});
                            c2->Release();
                        }
                        ctrl->get_CoreWebView2(&locked->webview);
                        if (locked->webview) {
                            std::string fullUrl = impl->ResolveResourceUrl(locked->resName, locked->url);
                            locked->webview->Navigate(Utf8ToWide(fullUrl).c_str());
                            locked->loaded = true;
                            for (const auto& pm : locked->pendingMsgs) {
                                std::wstring wmsg = Utf8ToWide(pm);
                                locked->webview->PostWebMessageAsJson(wmsg.c_str());
                            }
                            locked->pendingMsgs.clear();
                        }
                    });
                    impl->env->CreateCoreWebView2Controller(inst->hwnd, ctrlH);
                    ctrlH->Release();
                }
                if (!impl->duiTimerActive && impl->overlayHwnd) {
                    SetTimer(impl->overlayHwnd, 2, 33, nullptr);
                    impl->duiTimerActive = true;
                }
            } else if (m.kind == 7) {
                std::shared_ptr<NuiHost::Impl::DuiInstance> inst;
                {
                    std::lock_guard<std::mutex> dlk(impl->duiMapMutex);
                    auto dit = impl->duis.find(m.duiId);
                    if (dit != impl->duis.end()) inst = dit->second;
                }
                if (inst) {
                    inst->url = m.data;
                    if (inst->webview) {
                        std::string fullUrl = impl->ResolveResourceUrl(inst->resName, m.data);
                        inst->webview->Navigate(Utf8ToWide(fullUrl).c_str());
                    }
                }
            } else if (m.kind == 8) {
                std::shared_ptr<NuiHost::Impl::DuiInstance> victim;
                bool emptyNow = false;
                {
                    std::lock_guard<std::mutex> dlk(impl->duiMapMutex);
                    auto dit = impl->duis.find(m.duiId);
                    if (dit != impl->duis.end()) {
                        victim = std::move(dit->second);
                        impl->duis.erase(dit);
                    }
                    emptyNow = impl->duis.empty();
                }
                if (victim) {
                    if (victim->webview) { victim->webview->Release(); victim->webview = nullptr; }
                    if (victim->controller) { victim->controller->Close(); victim->controller->Release(); victim->controller = nullptr; }
                    if (victim->hwnd) { DestroyWindow(victim->hwnd); victim->hwnd = nullptr; }
                }
                if (emptyNow && impl->duiTimerActive && impl->overlayHwnd) {
                    KillTimer(impl->overlayHwnd, 2);
                    impl->duiTimerActive = false;
                }
            } else if (m.kind == 9) {
                std::shared_ptr<NuiHost::Impl::DuiInstance> inst;
                {
                    std::lock_guard<std::mutex> dlk(impl->duiMapMutex);
                    auto dit = impl->duis.find(m.duiId);
                    if (dit != impl->duis.end()) inst = dit->second;
                }
                if (inst) {
                    if (inst->webview && inst->loaded) {
                        inst->webview->PostWebMessageAsJson(Utf8ToWide(m.data).c_str());
                    } else {
                        inst->pendingMsgs.push_back(m.data);
                    }
                }
            } else if (m.kind == 10) {
                std::vector<std::shared_ptr<NuiHost::Impl::DuiInstance>> victims;
                {
                    std::lock_guard<std::mutex> dlk(impl->duiMapMutex);
                    for (auto& [did, inst] : impl->duis) victims.push_back(std::move(inst));
                    impl->duis.clear();
                }
                for (auto& victim : victims) {
                    if (victim->webview) { victim->webview->Release(); victim->webview = nullptr; }
                    if (victim->controller) { victim->controller->Close(); victim->controller->Release(); victim->controller = nullptr; }
                    if (victim->hwnd) { DestroyWindow(victim->hwnd); victim->hwnd = nullptr; }
                }
                if (impl->duiTimerActive && impl->overlayHwnd) {
                    KillTimer(impl->overlayHwnd, 2);
                    impl->duiTimerActive = false;
                }
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

NuiHost::NuiHost() : impl_(new Impl()) {}

NuiHost::~NuiHost() {
    Shutdown();
    delete impl_;
    impl_ = nullptr;
}

void NuiHost::SetCacheDir(const std::string& cacheDir) {
    if (!impl_) return;
    std::lock_guard<std::mutex> lk(impl_->cacheMutex);
    impl_->cacheDir = cacheDir;
}

bool NuiHost::Init(HWND gameHwnd, CallbackHandler onCallback, FrameLoadedHandler onFrameLoaded) {
    if (impl_->running.load()) return true;
    impl_->gameHwnd = gameHwnd;
    impl_->onCallback = std::move(onCallback);
    impl_->onFrameLoaded = std::move(onFrameLoaded);
    impl_->running.store(true);
    impl_->StartHttpAssetServer();

    impl_->uiThread = std::thread([this]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Gdiplus::GdiplusStartupInput gdiInput;
        ULONG_PTR gdiToken = 0;
        bool gdiOk = (Gdiplus::GdiplusStartup(&gdiToken, &gdiInput, nullptr) == Gdiplus::Ok);

        HMODULE ebv = LoadEmbeddedWebViewDll();
        if (!ebv) {
            GTAIVAdapter::Log("[NUI] EmbeddedBrowserWebView.dll not found; WebView2 NUI disabled");
            CoUninitialize();
            return;
        }
        auto createEnv = reinterpret_cast<CreateWebViewEnvFn>(
            GetProcAddress(ebv, "CreateWebViewEnvironmentWithOptionsInternal"));
        if (!createEnv) {
            GTAIVAdapter::Log("[NUI] CreateWebViewEnvironmentWithOptionsInternal missing");
            CoUninitialize();
            return;
        }

        HMODULE iconMod = GetModuleHandleW(L"FourMClient.dll");
        if (!iconMod) iconMod = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = NuiOverlayWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hIcon = static_cast<HICON>(LoadImageW(iconMod, MAKEINTRESOURCEW(1), IMAGE_ICON, 48, 48, LR_SHARED));
        wc.hIconSm = static_cast<HICON>(LoadImageW(iconMod, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, LR_SHARED));
        wc.lpszClassName = L"FourMNuiOverlayClass";
        RegisterClassExW(&wc);

        impl_->overlayHwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            L"FourMNuiOverlayClass", L"FourMNUI",
            WS_POPUP,
            0, 0, 1280, 720,
            nullptr, nullptr, wc.hInstance, impl_);
        if (impl_->overlayHwnd) {
            // The game script tick can be suspended while minimized.
            SetTimer(impl_->overlayHwnd, 1, 150, nullptr);
            MARGINS m{-1, -1, -1, -1};
            DwmExtendFrameIntoClientArea(impl_->overlayHwnd, &m);
        }

        impl_->UpdateOverlayRect();

        fs::path userData = fs::temp_directory_path() / "FourM_WebView2";
        std::error_code ec;
        fs::create_directories(userData, ec);

        auto* envHandler = new ComHandler([this](HRESULT hr, ICoreWebView2Environment* env) {
            if (FAILED(hr) || !env) {
                GTAIVAdapter::Log("[NUI] WebView2 environment creation failed hr=" + std::to_string(hr));
                return;
            }
            impl_->env = env;
            impl_->env->AddRef();

            auto* ctrlHandler = new CtrlHandler([this](HRESULT chr, ICoreWebView2Controller* ctrl) {
                if (FAILED(chr) || !ctrl) {
                    GTAIVAdapter::Log("[NUI] WebView2 controller creation failed hr=" + std::to_string(chr));
                    return;
                }
                impl_->controller = ctrl;
                impl_->controller->AddRef();

                ICoreWebView2Controller2* ctrl2 = nullptr;
                if (SUCCEEDED(ctrl->QueryInterface(IID_ICoreWebView2Controller2_Local, reinterpret_cast<void**>(&ctrl2))) && ctrl2) {
                    ctrl2->put_DefaultBackgroundColor(COREWEBVIEW2_COLOR{0, 0, 0, 0});
                    ctrl2->Release();
                }

                ctrl->get_CoreWebView2(&impl_->webview);
                if (impl_->webview) {
                    impl_->webview->AddScriptToExecuteOnDocumentCreated(kNuiBridgeJs, nullptr);

                    EventRegistrationToken tok{};
                    auto* msgHandler = new MsgHandler([this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) {
                        LPWSTR wjson = nullptr;
                        if (SUCCEEDED(args->get_WebMessageAsJson(&wjson)) && wjson) {
                            std::string raw = WideToUtf8(wjson);
                            CoTaskMemFree(wjson);
                            try {
                                auto j = nlohmann::json::parse(raw);
                                if (j.is_string()) j = nlohmann::json::parse(j.get<std::string>());
                                if (j.is_object() && j.value("__fourm_ready", false)) {
                                    impl_->hostPageReady = true;
                                    GTAIVAdapter::Log("[NUI] Host page ready, attaching " +
                                                      std::to_string(impl_->pendingPages.size()) + " HTTP frames");
                                    for (const auto& p : impl_->pendingPages) {
                                        std::string fullUrl = (p.second.rfind("http://", 0) == 0 || p.second.rfind("https://", 0) == 0)
                                            ? p.second
                                            : ("http://127.0.0.1:" + std::to_string(impl_->httpPort) + "/" + p.first + "/" + p.second);
                                        std::string js = "window.__fourmAddFrame && window.__fourmAddFrame(" +
                                                         nlohmann::json(p.first).dump() + ", " +
                                                         nlohmann::json(fullUrl).dump() + ");";
                                        std::wstring wjs = Utf8ToWide(js);
                                        impl_->webview->ExecuteScript(wjs.c_str(), nullptr);
                                    }
                                    impl_->pendingPages.clear();
                                    for (const auto& m : impl_->pendingMessages) {
                                        try {
                                            nlohmann::json envMsg = {
                                                {"__fourm_target", m.first},
                                                {"payload", nlohmann::json::parse(m.second)}
                                            };
                                            std::wstring wmsg = Utf8ToWide(envMsg.dump());
                                            impl_->webview->PostWebMessageAsJson(wmsg.c_str());
                                        } catch (...) {}
                                    }
                                    impl_->pendingMessages.clear();
                                    if (impl_->hasFocus.load() || impl_->hasCursor.load()) {
                                        impl_->ApplyFocusState();
                                    }
                                } else if (j.is_object() && j.contains("__fourm_frame_loaded")) {
                                    std::string fl = j.value("__fourm_frame_loaded", "");
                                    GTAIVAdapter::Log("[NUI] Frame loaded: " + fl);
                                    if (impl_->onFrameLoaded) impl_->onFrameLoaded(fl);
                                } else if (j.is_object() && j.contains("__fourm_cb") && impl_->onCallback) {
                                    impl_->onCallback(
                                        j.value("res", ""),
                                        j.value("__fourm_cb", ""),
                                        j.value("body", "{}"), j.value("request", 0u));
                                }
                            } catch (const std::exception&) { GTAIVAdapter::Log("[NUI] Invalid WebView message"); }
                        }
                    });
                    impl_->webview->add_WebMessageReceived(msgHandler, &tok);
                    msgHandler->Release();

                    auto* permHandler = new PermissionHandler();
                    EventRegistrationToken permTok{};
                    impl_->webview->add_PermissionRequested(permHandler, &permTok);
                    permHandler->Release();

                    std::string hostUrl = "http://127.0.0.1:" + std::to_string(impl_->httpPort) + "/host.html";
                    impl_->webview->Navigate(Utf8ToWide(hostUrl).c_str());

                    impl_->ready.store(true);
                    impl_->lastW = -1;
                    impl_->UpdateOverlayRect();
                    if (impl_->hasFocus.load() || impl_->hasCursor.load()) {
                        impl_->ApplyFocusState();
                    }
                    GTAIVAdapter::Log("[NUI] WebView2 transparent overlay initialized bounds=" +
                                      std::to_string(impl_->lastW) + "x" + std::to_string(impl_->lastH));
                }
            });
            env->CreateCoreWebView2Controller(impl_->overlayHwnd, ctrlHandler);
            ctrlHandler->Release();
        });

        createEnv(false, 0, userData.c_str(), nullptr, envHandler);
        envHandler->Release();

        MSG msg;
        while (impl_->running.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        while (impl_->cursorAdjust > 0) { ShowCursor(FALSE); --impl_->cursorAdjust; }
        {
            std::vector<std::shared_ptr<Impl::DuiInstance>> victims;
            {
                std::lock_guard<std::mutex> dlk(impl_->duiMapMutex);
                for (auto& [did, inst] : impl_->duis) victims.push_back(std::move(inst));
                impl_->duis.clear();
            }
            for (auto& victim : victims) {
                if (victim->webview) { victim->webview->Release(); victim->webview = nullptr; }
                if (victim->controller) { victim->controller->Close(); victim->controller->Release(); victim->controller = nullptr; }
                if (victim->hwnd) { DestroyWindow(victim->hwnd); victim->hwnd = nullptr; }
            }
        }
        if (impl_->webview) { impl_->webview->Release(); impl_->webview = nullptr; }
        if (impl_->controller) { impl_->controller->Close(); impl_->controller->Release(); impl_->controller = nullptr; }
        if (impl_->env) { impl_->env->Release(); impl_->env = nullptr; }
        if (impl_->overlayHwnd) { DestroyWindow(impl_->overlayHwnd); impl_->overlayHwnd = nullptr; }
        if (gdiOk) Gdiplus::GdiplusShutdown(gdiToken);
        CoUninitialize();
    });
    return true;
}

void NuiHost::Shutdown() {
    if (!impl_ || !impl_->running.exchange(false)) return;
    impl_->StopHttpAssetServer();
    if (impl_->overlayHwnd) PostMessageW(impl_->overlayHwnd, WM_QUIT, 0, 0);
    if (impl_->uiThread.joinable()) impl_->uiThread.join();
}

void NuiHost::LoadResourcePage(const std::string& resName, const std::string& urlOrPath) {
    if (!impl_) return;
    std::string rel = urlOrPath;
    if (rel.rfind("http://", 0) != 0 && rel.rfind("https://", 0) != 0) {
        std::replace(rel.begin(), rel.end(), '\\', '/');
        while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
    }
    impl_->Enqueue({0, resName, rel, false, false});
}

void NuiHost::RemoveResourcePage(const std::string& resName) {
    if (!impl_) return;
    impl_->Enqueue({4, resName, "", false, false});
}

void NuiHost::ClearResourcePages() {
    if (!impl_) return;
    impl_->Enqueue({5, "", "", false, false});
}

void NuiHost::PostNuiMessage(const std::string& resName, const std::string& jsonPayload) {
    if (!impl_) return;
    impl_->Enqueue({1, resName, jsonPayload, false, false});
}

void NuiHost::SetFocus(bool hasFocus, bool hasCursor, const std::string& owner) {
    if (!impl_) return;
    impl_->Enqueue({2, owner, "", hasFocus, hasCursor});
}

bool NuiHost::HasFocus() const {
    return impl_ && (impl_->hasFocus.load() || impl_->hasCursor.load());
}

HWND NuiHost::GetOverlayHwnd() const {
    return impl_ ? impl_->overlayHwnd : nullptr;
}

void NuiHost::SyncBounds(bool nativeMenuOpen) {
    if (!impl_ || !impl_->running.load()) return;
    impl_->nativeMenuOpen.store(nativeMenuOpen);
    impl_->Enqueue({3, "", "", false, false});
}

uint32_t NuiHost::CreateDui(const std::string& resName, const std::string& url, int width, int height) {
    if (!impl_ || !impl_->running.load()) return 0;
    uint32_t id = impl_->nextDuiId.fetch_add(1);
    auto inst = std::make_shared<Impl::DuiInstance>();
    inst->id = id;
    inst->resName = resName;
    inst->url = url;
    inst->w = std::clamp(width, 64, 1024);
    inst->h = std::clamp(height, 64, 1024);
    {
        std::lock_guard<std::mutex> dlk(impl_->duiMapMutex);
        impl_->duis[id] = inst;
    }
    Impl::PendingMsg pm{};
    pm.kind = 6;
    pm.duiId = id;
    pm.resName = resName;
    pm.data = url;
    pm.w = inst->w;
    pm.h = inst->h;
    impl_->Enqueue(std::move(pm));
    return id;
}

void NuiHost::SetDuiUrl(uint32_t duiId, const std::string& url) {
    if (!impl_ || !duiId) return;
    Impl::PendingMsg pm{};
    pm.kind = 7;
    pm.duiId = duiId;
    pm.data = url;
    impl_->Enqueue(std::move(pm));
}

void NuiHost::DestroyDui(uint32_t duiId) {
    if (!impl_ || !duiId) return;
    Impl::PendingMsg pm{};
    pm.kind = 8;
    pm.duiId = duiId;
    impl_->Enqueue(std::move(pm));
}

void NuiHost::SendDuiMessage(uint32_t duiId, const std::string& jsonPayload) {
    if (!impl_ || !duiId) return;
    Impl::PendingMsg pm{};
    pm.kind = 9;
    pm.duiId = duiId;
    pm.data = jsonPayload;
    impl_->Enqueue(std::move(pm));
}

void NuiHost::ClearDuis() {
    if (!impl_) return;
    Impl::PendingMsg pm{};
    pm.kind = 10;
    impl_->Enqueue(std::move(pm));
}

bool NuiHost::HasDui(uint32_t duiId) const {
    if (!impl_ || !duiId) return false;
    std::lock_guard<std::mutex> dlk(impl_->duiMapMutex);
    return impl_->duis.count(duiId) > 0;
}

bool NuiHost::CopyDuiFrameIfNewer(uint32_t duiId, uint64_t& inOutRev, int& outW, int& outH, std::vector<uint32_t>& outArgb) const {
    if (!impl_ || !duiId) return false;
    std::shared_ptr<Impl::DuiInstance> inst;
    {
        std::lock_guard<std::mutex> dlk(impl_->duiMapMutex);
        auto it = impl_->duis.find(duiId);
        if (it == impl_->duis.end()) return false;
        inst = it->second;
    }
    std::lock_guard<std::mutex> plk(inst->pixelMutex);
    if (inst->latest.revision == 0 || inst->latest.revision == inOutRev || inst->latest.argb.empty()) {
        return false;
    }
    inOutRev = inst->latest.revision;
    outW = inst->latest.w;
    outH = inst->latest.h;
    outArgb = inst->latest.argb;
    return true;
}

} // namespace fourm::client
