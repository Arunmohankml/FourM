#pragma once

#include <functional>
#include <cstdint>
#include <string>

struct HWND__;
using HWND = HWND__*;

namespace fourm::client {

class NuiHost {
public:
    using CallbackHandler = std::function<void(const std::string& resName, const std::string& cbName, const std::string& bodyJson, uint32_t request)>;
    using FrameLoadedHandler = std::function<void(const std::string& resName)>;

    NuiHost();
    ~NuiHost();

    bool Init(HWND gameHwnd, CallbackHandler onCallback, FrameLoadedHandler onFrameLoaded = nullptr);
    void Shutdown();

    void SetCacheDir(const std::string& cacheDir);

    // Load a resource's ui_page (relative path within cacheDir or full URL)
    void LoadResourcePage(const std::string& resName, const std::string& urlOrPath);
    void RemoveResourcePage(const std::string& resName);
    void ClearResourcePages();

    // Broadcast a SendNUIMessage JSON payload to all loaded NUI frames (or specific resource)
    void PostNuiMessage(const std::string& resName, const std::string& jsonPayload);

    // Toggle NUI input focus & cursor
    void SetFocus(bool hasFocus, bool hasCursor, const std::string& owner);
    bool HasFocus() const;
    HWND GetOverlayHwnd() const;

    // Called periodically to keep overlay aligned with game window
    void SyncBounds(bool nativeMenuOpen);

    struct Impl;

private:
    Impl* impl_ = nullptr;
};

} // namespace fourm::client
