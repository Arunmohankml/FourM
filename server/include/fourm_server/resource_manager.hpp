#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

struct lua_State;

namespace fourm::server {

class Server;

struct StreamedFileEntry {
    std::string relativePath;
    std::string kind; // "client_script", "shared_script", "stream_file", "data_file"
    std::string dataType;
    uint64_t sizeBytes = 0;
    uint64_t fnv1a64 = 0;
};

struct ResourceManifest {
    std::string name;
    std::string rootDir;
    std::string fxVersion;
    std::string game;
    std::vector<std::string> sharedScripts;
    std::vector<std::string> serverScripts;
    std::vector<std::string> clientScripts;
    std::vector<std::string> streamFiles;
    std::vector<std::pair<std::string, std::string>> dataFiles; // type -> relPath
    std::vector<std::string> dependencies;
    std::vector<std::string> serverExports;
    std::string uiPage;
    std::vector<StreamedFileEntry> streamedEntries;
    bool loaded = false;
    bool failed = false;
    std::string lastError;
};

struct LuaThread {
    int ref = -1;
    lua_State* co = nullptr;
    uint64_t wakeAtMs = 0;
    bool finished = false;
    std::string owner;
    std::string profileName;
};

struct LuaCallback {
    std::string resourceName;
    int funcRef = -1;
};

class ResourceManager {
public:
    explicit ResourceManager(Server& server);
    ~ResourceManager();

    bool Init();
    void Shutdown();

    bool EnsureResource(const std::string& resourcesRoot, const std::string& name);
    bool StopResource(const std::string& name);
    bool RestartResource(const std::string& resourcesRoot, const std::string& name);

    void Tick(uint64_t nowMs);

    bool DispatchServerEvent(const std::string& eventName, uint16_t sourcePlayerId, const std::string& jsonArgs);
    bool ExecuteCommand(uint16_t sourcePlayerId, const std::string& commandName, const std::vector<std::string>& args);

    std::vector<ResourceManifest> ListResources() const;
    std::string BuildResourcesJson() const;
    std::string BuildSingleResourceJson(const std::string& name) const;
    void SetRuntimeHotReloadEnabled(bool enabled) { runtimeHotReload_ = enabled; }
    bool ReadStreamedFile(const std::string& resourceName, const std::string& relPath, std::string& outBytes) const;

    // Lua C-API helpers
    lua_State* State() const { return L_; }
    Server& GetServer() { return server_; }
    void AddThread(lua_State* co, int ref);
    void AddDelayedThread(lua_State* co, int ref, uint64_t delayMs);
    const std::string& CurrentResource() const { return currentLoadingResource_; }
    bool ReadAnyResourceFile(const std::string& resourceName, const std::string& relPath, std::string& outBytes) const;
    void AddEventHandler(const std::string& name, int ref);
    void RegisterNetEvent(const std::string& name);
    void RegisterCommand(const std::string& name, int ref);
    uint32_t AddStateBagChangeHandler(const std::string& keyFilter, const std::string& bagFilter, int ref);
    bool RemoveStateBagChangeHandler(uint32_t cookie);
    void DispatchStateBagChange(const std::string& bagName, const std::string& key, const std::string& valJson, bool replicated);

private:
    bool ParseManifest(const std::string& manifestPath, ResourceManifest& out);
    bool RunScriptFile(const std::string& resourceName, const std::string& filePath);

    uint64_t nextThreadWake_=0, threadGeneration_=0, profileSince_=0;
    struct LuaCost { uint64_t calls=0, micros=0, worst=0; };
    std::unordered_map<std::string,LuaCost> luaCosts_;
    Server& server_;
    lua_State* L_ = nullptr;
    std::unordered_map<std::string, ResourceManifest> resources_;
    std::unordered_map<std::string, std::vector<LuaCallback>> eventHandlers_;
    std::unordered_map<std::string, bool> netEvents_;
    std::unordered_map<std::string, LuaCallback> commands_;
    struct StateBagHandler {
        uint32_t cookie = 0;
        std::string keyFilter;
        std::string bagFilter;
        std::string resourceName;
        int funcRef = -1;
    };
    std::vector<StateBagHandler> stateBagHandlers_;
    uint32_t nextStateBagCookie_ = 1;
    std::vector<LuaThread> threads_;
    std::string currentLoadingResource_;
    bool runtimeHotReload_ = false;
};

} // namespace fourm::server
