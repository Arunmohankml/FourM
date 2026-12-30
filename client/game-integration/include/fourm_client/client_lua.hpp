#pragma once

#include "fourm_client/nui_host.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct lua_State;

namespace fourm::client {

class GTAIVAdapter;

struct ClientLuaThread {
    int ref = -1;
    lua_State* co = nullptr;
    uint64_t wakeAtMs = 0;
    std::string ownerResource;
    std::string profileName;
};

class ClientLuaRuntime {
public:
    using SendServerEventFn = std::function<void(const std::string& eventName, const std::string& jsonArgs)>;
    using SendStateBagFn = std::function<void(const std::string& bagName, const std::string& key, const std::string& valJson, bool replicated)>;
    using RoutingBucketFn = std::function<uint32_t()>;

    explicit ClientLuaRuntime(GTAIVAdapter& adapter);
    ~ClientLuaRuntime();

    bool Init(const std::string& nativesLuaPath);
    void Shutdown();
    bool RunFile(const std::string& path);
    bool RunString(const std::string& code, const std::string& chunkName = "inline");
    void Tick(uint64_t nowMs);
    void DispatchNetEvent(const std::string& eventName, const std::string& jsonArgs, const std::string& resourceFilter = "");
    void DispatchStateBagChange(const std::string& bagName, const std::string& key, const std::string& valJson, bool replicated);
    void SetSendServerEventCallback(SendServerEventFn cb) { sendServerEvent_ = std::move(cb); }
    void SetSendStateBagCallback(SendStateBagFn cb) { sendStateBag_ = std::move(cb); }
    void SetRoutingBucketQueryCallback(RoutingBucketFn cb) { getRoutingBucket_ = std::move(cb); }
    void SetLocalStateBag(const std::string& bagName, const std::string& key, const std::string& valJson, bool replicated);
    std::string GetLocalStateBag(const std::string& bagName, const std::string& key) const;
    uint32_t QueryRoutingBucket() const { return getRoutingBucket_ ? getRoutingBucket_() : 0; }
    uint32_t AddStateBagChangeHandler(const std::string& keyFilter, const std::string& bagFilter, int ref);
    bool RemoveStateBagChangeHandler(uint32_t cookie);

    void SetLocalPlayerInfo(uint16_t id, const std::string& name);
    bool EnsureNuiInitialized();
    void ShowLauncherUi(const std::string& url);
    void HideLauncherUi();
    bool LoadDownloadedResources(const std::string& cacheDir);
    bool StopClientResource(const std::string& resName);
    bool ReloadClientResource(const std::string& cacheDir, const std::string& resName, const std::string& singleManifestJson);
    void TrackResourceEntity(uint8_t kind, uint32_t handle);
    void UntrackResourceEntity(uint8_t kind, uint32_t handle);
    void TrackResourceDui(uint32_t duiId);
    void UntrackResourceDui(uint32_t duiId);
    void SyncNuiBounds();

    GTAIVAdapter& Adapter() { return adapter_; }
    NuiHost& Nui() { return nui_; }
    uint16_t LocalPlayerId() const { return localPlayerId_; }
    const std::string& LocalPlayerName() const { return localPlayerName_; }
    const std::string& CurrentResource() const { return currentResource_; }
    void RequireNextFrame() { frameSensitive_ = true; }
    void SetCurrentResource(const std::string& res);

    void AddThread(lua_State* co, int ref);
    void AddEventHandler(const std::string& name, int ref);
    void QueueNuiCallback(const std::string& resource, const std::string& name, const std::string& body, uint32_t request = 0);
    void AddNuiCallback(const std::string& cbName, int ref);
    void AddCommand(const std::string& cmdName, int ref);
    bool ExecuteClientCommand(const std::string& cmdLine);
    void SendToServer(const std::string& name, const std::string& jsonArgs);
    void SetNuiFocusFromResource(const std::string& resName, bool hasFocus, bool hasCursor);
    bool IsHudResource(const std::string& resName) const;
    bool CanSendNuiMessage(const std::string& resName) const;

private:
    struct PendingNuiCb {
        std::string resName;
        std::string cbName;
        std::string bodyJson;
        uint32_t request = 0;
    };

    GTAIVAdapter& adapter_;
    NuiHost nui_;
    lua_State* L_ = nullptr;
    std::vector<ClientLuaThread> threads_;
    std::vector<ClientLuaThread> pendingThreads_;
    bool insideTick_ = false;
    uint64_t nextThreadWake_=0, profileSince_=0;
    struct LuaCost { uint64_t calls=0, micros=0, worst=0; };
    std::unordered_map<std::string,LuaCost> luaCosts_;
    bool frameSensitive_ = false;
    struct OwnedRef { int ref = -1; std::string owner; };
    struct EventHandler { int ref; std::string owner; };
    std::unordered_map<std::string, std::vector<EventHandler>> eventHandlers_;
    std::unordered_map<std::string, OwnedRef> nuiCallbacks_;
    std::unordered_map<std::string, OwnedRef> commands_;
    struct OwnedHandle { uint8_t kind = 0; uint32_t handle = 0; };
    std::unordered_map<std::string, std::vector<OwnedHandle>> resHandles_;
    std::unordered_map<uint32_t, std::string> duiOwners_;
    bool ExecuteSingleResource(const std::string& resObjJson, const std::string& cacheDir, int& scriptsRun, int& uiLoaded);
    struct StateBagHandler {
        uint32_t cookie = 0;
        std::string keyFilter;
        std::string bagFilter;
        std::string owner;
        int ref = -1;
    };
    std::vector<StateBagHandler> stateBagHandlers_;
    uint32_t nextStateBagCookie_ = 1;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> localStateBags_;
    std::mutex nuiCbMutex_;
    std::vector<PendingNuiCb> pendingNuiCbs_;
    SendServerEventFn sendServerEvent_;
    SendStateBagFn sendStateBag_;
    RoutingBucketFn getRoutingBucket_;
    uint16_t localPlayerId_ = 0;
    std::string localPlayerName_ = "Player";
    std::string currentResource_ = "fourm";
    std::string focusedResource_;
    bool focusedHasKeyboard_ = false;
    bool focusedHasCursor_ = false;
    bool resourcesLoaded_ = false;
    bool nuiInitialized_ = false;
};

} // namespace fourm::client
