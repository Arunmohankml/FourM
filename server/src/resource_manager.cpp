#include "fourm_server/resource_manager.hpp"
#include "fourm/packfile.hpp"
#include <chrono>
#include "fourm_server/server.hpp"
#include "fourm_server/logger.hpp"
#include "nlohmann/json.hpp"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

#include <filesystem>
#include <fstream>

namespace fourm::server {

namespace {
struct CachedFileMeta {
    uint64_t size = 0;
    int64_t mtimeTicks = 0;
    uint64_t hash = 0;
};

std::mutex g_hashCacheMutex;
std::unordered_map<std::string, CachedFileMeta> g_hashCache;
std::filesystem::path g_hashCachePath;
bool g_hashCacheLoaded = false;

void EnsureHashCacheLoaded(const std::filesystem::path& resourcesRoot) {
    if (g_hashCacheLoaded) return;
    g_hashCacheLoaded = true;
    std::filesystem::path serverRoot = resourcesRoot.parent_path();
    if (serverRoot.empty()) serverRoot = ".";
    g_hashCachePath = serverRoot / "cache" / "resource_index.json";
    std::ifstream in(g_hashCachePath);
    if (!in.is_open()) return;
    try {
        nlohmann::json j;
        in >> j;
        if (!j.is_object()) return;
        for (auto it = j.begin(); it != j.end(); ++it) {
            if (!it.value().is_object()) continue;
            CachedFileMeta meta;
            meta.size = it.value().value("s", uint64_t(0));
            meta.mtimeTicks = it.value().value("m", int64_t(0));
            meta.hash = it.value().value("h", uint64_t(0));
            if (meta.hash != 0) g_hashCache[it.key()] = meta;
        }
        Logger::Log(LogLevel::Info, "Resource",
                    "Loaded persistent resource index cache (" + std::to_string(g_hashCache.size()) + " entries)");
    } catch (...) {
        g_hashCache.clear();
    }
}

void SaveHashCacheLocked() {
    if (g_hashCachePath.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(g_hashCachePath.parent_path(), ec);
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [key, meta] : g_hashCache) {
        j[key] = {{"s", meta.size}, {"m", meta.mtimeTicks}, {"h", meta.hash}};
    }
    std::filesystem::path tmp = g_hashCachePath;
    tmp += ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return;
    std::string dumped = j.dump();
    out.write(dumped.data(), static_cast<std::streamsize>(dumped.size()));
    out.close();
    std::filesystem::rename(tmp, g_hashCachePath, ec);
}

ResourceManager* GetRM(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, "__fourm_rm");
    auto* rm = static_cast<ResourceManager*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return rm;
}

int Lua_Print(lua_State* L) {
    int n = lua_gettop(L);
    std::string out;
    for (int i = 1; i <= n; ++i) {
        if (i > 1) out += "\t";
        size_t len = 0;
        const char* s = luaL_tolstring(L, i, &len);
        out += (s ? std::string(s, len) : "nil");
        lua_pop(L, 1);
    }
    Logger::Log(LogLevel::Info, "Lua", out);
    return 0;
}

int Lua_RegisterNetEvent(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (auto* rm = GetRM(L)) {
        rm->RegisterNetEvent(name);
    }
    return 0;
}

int Lua_AddEventHandler(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    if (auto* rm = GetRM(L)) {
        rm->AddEventHandler(name, ref);
    }
    return 0;
}

int Lua_RegisterCommand(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    if (auto* rm = GetRM(L)) {
        rm->RegisterCommand(name, ref);
    }
    return 0;
}

nlohmann::json LuaValueToJson(lua_State* L, int idx, int depth = 0) {
    if (depth > 16 || !lua_checkstack(L, 4)) return nullptr;
    int t = lua_type(L, idx);
    if (t == LUA_TBOOLEAN) return static_cast<bool>(lua_toboolean(L, idx));
    if (t == LUA_TNUMBER) {
        if (lua_isinteger(L, idx)) return static_cast<int64_t>(lua_tointeger(L, idx));
        return lua_tonumber(L, idx);
    }
    if (t == LUA_TSTRING) return std::string(lua_tostring(L, idx));
    if (t == LUA_TTABLE) {
        int absIdx = lua_absindex(L, idx);
        // Preserve dense one-based tables. Keep mixed and sparse tables as objects.
        size_t length = lua_rawlen(L, absIdx);
        bool dense = length > 0;
        size_t count = 0;
        lua_pushnil(L);
        while (lua_next(L, absIdx)) {
            ++count;
            if (!lua_isinteger(L, -2) || lua_tointeger(L, -2) < 1 ||
                static_cast<size_t>(lua_tointeger(L, -2)) > length) dense = false;
            lua_pop(L, 1);
        }
        if (dense && count == length) {
            auto array = nlohmann::json::array();
            for (size_t i = 1; i <= length; ++i) {
                lua_rawgeti(L, absIdx, i);
                array.push_back(LuaValueToJson(L, -1, depth + 1));
                lua_pop(L, 1);
            }
            return array;
        }
        nlohmann::json obj = nlohmann::json::object();
        lua_pushnil(L);
        while (lua_next(L, absIdx) != 0) {
            std::string key;
            if (lua_type(L, -2) == LUA_TSTRING) key = lua_tostring(L, -2);
            else if (lua_isinteger(L, -2)) key = std::to_string(lua_tointeger(L, -2));
            if (!key.empty()) obj[key] = LuaValueToJson(L, -1, depth + 1);
            lua_pop(L, 1);
        }
        return obj;
    }
    return nullptr;
}

int Lua_TriggerEvent(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    nlohmann::json arr = nlohmann::json::array();
    int top = lua_gettop(L);
    for (int i = 2; i <= top; ++i) {
        arr.push_back(LuaValueToJson(L, i));
    }
    if (auto* rm = GetRM(L)) {
        rm->DispatchServerEvent(name, INVALID_PLAYER_ID, arr.dump());
    }
    return 0;
}

int Lua_TriggerClientEvent(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int target = static_cast<int>(luaL_checkinteger(L, 2));
    uint16_t targetId = (target < 0) ? INVALID_PLAYER_ID : static_cast<uint16_t>(target);

    nlohmann::json arr = nlohmann::json::array();
    int top = lua_gettop(L);
    for (int i = 3; i <= top; ++i) {
        arr.push_back(LuaValueToJson(L, i));
    }
    if (auto* rm = GetRM(L)) {
        rm->GetServer().TriggerClientEvent(name, targetId, arr.dump());
    }
    return 0;
}

int Lua_GetPlayers(lua_State* L) {
    lua_newtable(L);
    if (auto* rm = GetRM(L)) {
        auto players = rm->GetServer().GetPlayerIds();
        int idx = 1;
        for (const auto& p : players) {
            lua_pushinteger(L, p);
            lua_rawseti(L, -2, idx++);
        }
    }
    return 1;
}

int Lua_GetPlayerName(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    if (auto* rm = GetRM(L)) {
        Server::ScriptPlayer p;
        if (rm->GetServer().GetScriptPlayer(id, p)) {
            lua_pushstring(L, p.name.c_str());
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

int Lua_GetPlayerPing(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    if (auto* rm = GetRM(L)) {
        Server::ScriptPlayer p;
        if (rm->GetServer().GetScriptPlayer(id, p)) {
            lua_pushinteger(L, p.ping);
            return 1;
        }
    }
    lua_pushinteger(L, -1);
    return 1;
}

int Lua_GetPlayerPosition(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    if (auto* rm = GetRM(L)) {
        Server::ScriptPlayer p;
        if (rm->GetServer().GetScriptPlayer(id, p)) {
            lua_pushnumber(L, p.position.x);
            lua_pushnumber(L, p.position.y);
            lua_pushnumber(L, p.position.z);
            return 3;
        }
    }
    return 0;
}

int Lua_SetPlayerPosition(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    Vec3 pos{
        static_cast<float>(luaL_checknumber(L, 2)),
        static_cast<float>(luaL_checknumber(L, 3)),
        static_cast<float>(luaL_checknumber(L, 4))
    };
    bool ok = false;
    if (auto* rm = GetRM(L)) {
        ok = rm->GetServer().SetPlayerPosition(id, pos);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int Lua_SetPlayerHealth(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    float hp = static_cast<float>(luaL_checknumber(L, 2));
    bool ok = false;
    if (auto* rm = GetRM(L)) {
        ok = rm->GetServer().SetPlayerHealth(id, hp);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int Lua_CreateVehicle(lua_State* L) {
    uint32_t model = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    Vec3 pos{
        static_cast<float>(luaL_checknumber(L, 2)),
        static_cast<float>(luaL_checknumber(L, 3)),
        static_cast<float>(luaL_checknumber(L, 4))
    };
    float heading = static_cast<float>(luaL_optnumber(L, 5, 0.0));
    uint32_t id = INVALID_ENTITY_ID;
    if (auto* rm = GetRM(L)) {
        id = rm->GetServer().CreateServerVehicle(model, pos, heading);
    }
    lua_pushinteger(L, id);
    return 1;
}

int Lua_GetVehicle(lua_State* L) {
    uint32_t eid = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    if (auto* rm = GetRM(L)) {
        auto vehs = rm->GetServer().GetVehiclesSnapshot();
        auto it = vehs.find(eid);
        if (it != vehs.end()) {
            lua_newtable(L);
            lua_pushinteger(L, it->second.entityId); lua_setfield(L, -2, "id");
            lua_pushinteger(L, it->second.modelHash); lua_setfield(L, -2, "model");
            lua_pushnumber(L, it->second.position.x); lua_setfield(L, -2, "x");
            lua_pushnumber(L, it->second.position.y); lua_setfield(L, -2, "y");
            lua_pushnumber(L, it->second.position.z); lua_setfield(L, -2, "z");
            lua_pushnumber(L, it->second.health); lua_setfield(L, -2, "health");
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

int Lua_SetWeather(lua_State* L) {
    int weather = static_cast<int>(luaL_checkinteger(L, 1));
    if (auto* rm = GetRM(L)) {
        rm->GetServer().SetWorldState(-1, -1, weather);
    }
    return 0;
}

int Lua_SetTime(lua_State* L) {
    int h = static_cast<int>(luaL_checkinteger(L, 1));
    int m = static_cast<int>(luaL_checkinteger(L, 2));
    if (auto* rm = GetRM(L)) {
        rm->GetServer().SetWorldState(h, m, -1);
    }
    return 0;
}

int Lua_CreateThread(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_State* co = lua_newthread(L);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushvalue(L, 1);
    lua_xmove(L, co, 1);
    if (auto* rm = GetRM(L)) {
        rm->AddThread(co, ref);
    }
    return 0;
}

int Lua_Wait(lua_State* L) {
    lua_Integer ms = luaL_checkinteger(L, 1);
    lua_pushinteger(L, ms < 0 ? 0 : ms);
    return lua_yield(L, 1);
}

thread_local bool g_eventCanceled = false;

int Lua_CancelEvent(lua_State*) {
    g_eventCanceled = true;
    return 0;
}

int Lua_WasEventCanceled(lua_State* L) {
    lua_pushboolean(L, g_eventCanceled ? 1 : 0);
    return 1;
}

int Lua_GetCurrentResourceName(lua_State* L) {
    if (auto* rm = GetRM(L)) {
        lua_pushstring(L, rm->CurrentResource().c_str());
        return 1;
    }
    lua_pushstring(L, "");
    return 1;
}

int Lua_DropPlayer(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    const char* reason = luaL_optstring(L, 2, "Dropped by server script");
    if (auto* rm = GetRM(L)) {
        rm->GetServer().KickPlayer(id, reason);
    }
    return 0;
}

int Lua_GetPlayerEndpoint(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    if (auto* rm = GetRM(L)) {
        Server::ScriptPlayer p;
        if (rm->GetServer().GetScriptPlayer(id, p)) {
            lua_pushstring(L, p.endpoint.ToString().c_str());
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

int Lua_GetNumPlayerIndices(lua_State* L) {
    if (auto* rm = GetRM(L)) {
        lua_pushinteger(L, static_cast<lua_Integer>(rm->GetServer().GetPlayerIds().size()));
        return 1;
    }
    lua_pushinteger(L, 0);
    return 1;
}

int Lua_LoadResourceFile(lua_State* L) {
    const char* resName = luaL_checkstring(L, 1);
    const char* fileName = luaL_checkstring(L, 2);
    if (auto* rm = GetRM(L)) {
        std::string content;
        if (rm->ReadAnyResourceFile(resName, fileName, content)) {
            lua_pushlstring(L, content.data(), content.size());
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

int Lua_SetTimeout(lua_State* L) {
    lua_Integer ms = luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_State* co = lua_newthread(L);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushvalue(L, 2);
    lua_xmove(L, co, 1);
    if (auto* rm = GetRM(L)) {
        rm->AddDelayedThread(co, ref, static_cast<uint64_t>(ms > 0 ? ms : 0));
    }
    return 0;
}

int Lua_SetGameType(lua_State* L) {
    const char* gt = luaL_checkstring(L, 1);
    if (auto* rm = GetRM(L)) rm->GetServer().SetGamemode(gt ? gt : "Freeroam");
    return 0;
}

int Lua_SetMapName(lua_State* L) {
    const char* mn = luaL_checkstring(L, 1);
    if (auto* rm = GetRM(L)) rm->GetServer().SetMapname(mn ? mn : "Liberty City");
    return 0;
}

int Lua_GetHostId(lua_State* L) {
    lua_pushinteger(L, 0);
    return 1;
}

int Lua_GetInvokingResource(lua_State* L) {
    if (auto* rm = GetRM(L)) {
        lua_pushstring(L, rm->CurrentResource().c_str());
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

int Lua_GetPlayerGuid(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    if (auto* rm = GetRM(L)) {
        Server::ScriptPlayer p;
        if (rm->GetServer().GetScriptPlayer(id, p)) {
            std::string guid = "fourm:" + p.name + ":" + std::to_string(p.id);
            lua_pushstring(L, guid.c_str());
            return 1;
        }
    }
    lua_pushnil(L);
    return 1;
}

int Lua_GetPlayerIdentifiers(lua_State* L) {
    uint16_t id = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    lua_newtable(L);
    if (auto* rm = GetRM(L)) {
        Server::ScriptPlayer p;
        if (rm->GetServer().GetScriptPlayer(id, p)) {
            lua_pushstring(L, ("ip:" + p.ipString).c_str()); lua_rawseti(L, -2, 1);
            lua_pushstring(L, ("name:" + p.name).c_str()); lua_rawseti(L, -2, 2);
        }
    }
    return 1;
}

int Lua_SaveResourceFile(lua_State* L) {
    const char* resName = luaL_checkstring(L, 1);
    const char* fileName = luaL_checkstring(L, 2);
    size_t len = 0;
    const char* data = luaL_checklstring(L, 3, &len);
    bool ok = false;
    if (auto* rm = GetRM(L)) {
        for (const auto& r : rm->ListResources()) {
            if (r.name == resName && std::string(fileName).find("..") == std::string::npos) {
                std::filesystem::path fp = std::filesystem::path(r.rootDir) / fileName;
                std::error_code ec;
                std::filesystem::create_directories(fp.parent_path(), ec);
                std::ofstream f(fp, std::ios::binary);
                if (f.is_open()) {
                    f.write(data, static_cast<std::streamsize>(len));
                    ok = true;
                }
                break;
            }
        }
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int Lua_StartResource(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    bool ok = false;
    if (auto* rm = GetRM(L)) {
        ok = rm->EnsureResource(rm->GetServer().GetResourcesRoot(), name);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int Lua_StopResource(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    bool ok = false;
    if (auto* rm = GetRM(L)) {
        ok = rm->StopResource(name);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int Lua_RestartResource(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    bool ok = false;
    if (auto* rm = GetRM(L)) {
        ok = rm->RestartResource(rm->GetServer().GetResourcesRoot(), name);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int Lua_ExecuteCommand(lua_State* L) {
    const char* cmd = luaL_checkstring(L, 1);
    if (auto* rm = GetRM(L)) {
        rm->GetServer().HandleConsoleCommand(cmd ? cmd : "");
    }
    return 0;
}

int Lua_ExecutePlayerCommand(lua_State* L) {
    uint16_t pid = static_cast<uint16_t>(luaL_optinteger(L, 1, INVALID_PLAYER_ID));
    const char* cmdLine = luaL_optstring(L, 2, "");
    bool handled = false;
    if (auto* rm = GetRM(L); rm && cmdLine && *cmdLine) {
        std::istringstream iss(cmdLine);
        std::string cmd;
        iss >> cmd;
        std::vector<std::string> args;
        std::string a;
        while (iss >> a) args.push_back(a);
        if (!cmd.empty()) {
            handled = rm->ExecuteCommand(pid, cmd, args);
        }
    }
    lua_pushboolean(L, handled ? 1 : 0);
    return 1;
}

int Lua_GetResourceState(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    std::string state = "missing";
    if (auto* rm = GetRM(L)) {
        for (const auto& r : rm->ListResources()) {
            if (r.name == name) {
                state = r.loaded ? "started" : (r.failed ? "failed" : "stopped");
                break;
            }
        }
    }
    lua_pushstring(L, state.c_str());
    return 1;
}

int Lua_JsonEncode(lua_State* L) {
    if (lua_gettop(L) < 1) { lua_pushstring(L, "null"); return 1; }
    nlohmann::json j = LuaValueToJson(L, 1);
    lua_pushstring(L, j.dump().c_str());
    return 1;
}

void PushJsonToLua(lua_State* L, const nlohmann::json& j, int depth = 0);

int Lua_JsonDecode(lua_State* L) {
    const char* s = luaL_checkstring(L, 1);
    try {
        auto j = nlohmann::json::parse(s);
        PushJsonToLua(L, j);
    } catch (...) {
        lua_pushnil(L);
    }
    return 1;
}

int Lua_SetPlayerRoutingBucket(lua_State* L) {
    uint16_t pid = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    uint32_t bucket = static_cast<uint32_t>(luaL_checkinteger(L, 2));
    if (auto* rm = GetRM(L)) rm->GetServer().SetPlayerRoutingBucket(pid, bucket);
    return 0;
}

int Lua_GetPlayerRoutingBucket(lua_State* L) {
    uint16_t pid = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    uint32_t bucket = 0;
    if (auto* rm = GetRM(L)) bucket = rm->GetServer().GetPlayerRoutingBucket(pid);
    lua_pushinteger(L, static_cast<lua_Integer>(bucket));
    return 1;
}

int Lua_SetEntityRoutingBucket(lua_State* L) {
    uint32_t nid = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    uint32_t bucket = static_cast<uint32_t>(luaL_checkinteger(L, 2));
    if (auto* rm = GetRM(L)) rm->GetServer().SetEntityRoutingBucket(nid, bucket);
    return 0;
}

int Lua_GetEntityRoutingBucket(lua_State* L) {
    uint32_t nid = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    uint32_t bucket = 0;
    if (auto* rm = GetRM(L)) bucket = rm->GetServer().GetEntityRoutingBucket(nid);
    lua_pushinteger(L, static_cast<lua_Integer>(bucket));
    return 1;
}

int Lua_SetStateBagRaw(lua_State* L) {
    const char* bag = luaL_checkstring(L, 1);
    const char* key = luaL_checkstring(L, 2);
    std::string valJson = lua_isnil(L, 3) ? "null" : LuaValueToJson(L, 3).dump();
    bool replicated = lua_isnoneornil(L, 4) ? true : (lua_toboolean(L, 4) != 0);
    if (auto* rm = GetRM(L)) {
        rm->GetServer().SetStateBag(bag, key, valJson, replicated);
        if (&rm->GetServer().Resources() != rm) {
            rm->DispatchStateBagChange(bag, key, valJson, replicated);
        }
    }
    return 0;
}

int Lua_GetStateBagRaw(lua_State* L) {
    const char* bag = luaL_checkstring(L, 1);
    const char* key = luaL_checkstring(L, 2);
    if (auto* rm = GetRM(L)) {
        std::string v = rm->GetServer().GetStateBag(bag, key);
        if (!v.empty() && v != "null") {
            auto j = nlohmann::json::parse(v, nullptr, false);
            if (!j.is_discarded()) {
                PushJsonToLua(L, j);
                return 1;
            }
        }
    }
    lua_pushnil(L);
    return 1;
}

int Lua_AddStateBagChangeHandler(lua_State* L) {
    std::string keyFilter = lua_isnil(L, 1) ? "" : luaL_checkstring(L, 1);
    std::string bagFilter = lua_isnil(L, 2) ? "" : luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    lua_pushvalue(L, 3);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    uint32_t cookie = 0;
    if (auto* rm = GetRM(L)) cookie = rm->AddStateBagChangeHandler(keyFilter, bagFilter, ref);
    lua_pushinteger(L, static_cast<lua_Integer>(cookie));
    return 1;
}

int Lua_RemoveStateBagChangeHandler(lua_State* L) {
    uint32_t cookie = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    bool ok = false;
    if (auto* rm = GetRM(L)) ok = rm->RemoveStateBagChangeHandler(cookie);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int Lua_IsPlayerReplication(lua_State* L) {
    uint16_t pid = static_cast<uint16_t>(luaL_checkinteger(L, 1));
    bool rep = false;
    if (auto* rm = GetRM(L)) rep = rm->GetServer().IsPlayerReplication(pid);
    lua_pushboolean(L, rep ? 1 : 0);
    return 1;
}

int Lua_SyncWorldPedState(lua_State* L) {
    auto* rm = GetRM(L);
    if (!rm) return 0;
    uint32_t pedId = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    uint16_t owner = static_cast<uint16_t>(luaL_optinteger(L, 2, 0));
    uint32_t model = static_cast<uint32_t>(luaL_optinteger(L, 3, 0));
    Vec3 pos{static_cast<float>(luaL_optnumber(L, 4, 0.0)),
             static_cast<float>(luaL_optnumber(L, 5, 0.0)),
             static_cast<float>(luaL_optnumber(L, 6, 0.0))};
    float heading = static_cast<float>(luaL_optnumber(L, 7, 0.0));
    Vec3 vel{static_cast<float>(luaL_optnumber(L, 8, 0.0)),
             static_cast<float>(luaL_optnumber(L, 9, 0.0)),
             static_cast<float>(luaL_optnumber(L, 10, 0.0))};
    float speed = static_cast<float>(luaL_optnumber(L, 11, 0.0));
    uint16_t moveFlags = static_cast<uint16_t>(luaL_optinteger(L, 12, 0));
    uint32_t aiTask = static_cast<uint32_t>(luaL_optinteger(L, 13, 0));
    bool ragdoll = lua_toboolean(L, 14) != 0;
    float hp = static_cast<float>(luaL_optnumber(L, 15, 100.0));
    bool dead = hp <= 0.0f && hp >= 0.0f;
    rm->GetServer().SyncWorldPedState(pedId, owner, model, pos, heading, vel, speed, moveFlags, aiTask, ragdoll, hp, dead);
    return 0;
}

int Lua_SyncWorldTrafficState(lua_State* L) {
    auto* rm = GetRM(L);
    if (!rm) return 0;
    uint32_t id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    uint16_t owner = static_cast<uint16_t>(luaL_optinteger(L, 2, 0));
    uint32_t model = static_cast<uint32_t>(luaL_optinteger(L, 3, 0));
    Vec3 pos{static_cast<float>(luaL_optnumber(L, 4, 0.0)),
             static_cast<float>(luaL_optnumber(L, 5, 0.0)),
             static_cast<float>(luaL_optnumber(L, 6, 0.0))};
    float heading = static_cast<float>(luaL_optnumber(L, 7, 0.0));
    float pitch = static_cast<float>(luaL_optnumber(L, 8, 0.0));
    float roll = static_cast<float>(luaL_optnumber(L, 9, 0.0));
    Vec3 vel{static_cast<float>(luaL_optnumber(L, 10, 0.0)),
             static_cast<float>(luaL_optnumber(L, 11, 0.0)),
             static_cast<float>(luaL_optnumber(L, 12, 0.0))};
    float hp = static_cast<float>(luaL_optnumber(L, 13, 1000.0));
    uint16_t flags = static_cast<uint16_t>(luaL_optinteger(L, 14, 0));
    uint16_t epoch = static_cast<uint16_t>(luaL_optinteger(L, 15, 0));
    rm->GetServer().SyncWorldTrafficState(id, owner, model, pos, heading, pitch, roll, vel, hp, flags, epoch);
    return 0;
}

int Lua_RemoveWorldEntity(lua_State* L) {
    auto* rm = GetRM(L);
    if (!rm) return 0;
    const char* kind = luaL_optstring(L, 1, "");
    uint32_t id = static_cast<uint32_t>(luaL_optinteger(L, 2, 0));
    if (kind && *kind && id) rm->GetServer().RemoveWorldEntity(kind, id);
    return 0;
}
} // namespace

ResourceManager::ResourceManager(Server& server) : server_(server) {}

ResourceManager::~ResourceManager() {
    Shutdown();
}

bool ResourceManager::Init() {
    Shutdown();
    L_ = luaL_newstate();
    if (!L_) return false;
    luaL_openlibs(L_);
    lua_gc(L_, LUA_GCINC, 140, 100, 12);

    lua_pushlightuserdata(L_, this);
    lua_setfield(L_, LUA_REGISTRYINDEX, "__fourm_rm");

    lua_register(L_, "print", Lua_Print);
    lua_register(L_, "Print", Lua_Print);
    lua_register(L_, "RequireAccountLogin", [](lua_State* L) -> int {
        GetRM(L)->GetServer().RequireLogin();
        return 0;
    });
    lua_register(L_, "RegisterNetEvent", Lua_RegisterNetEvent);
    lua_register(L_, "RegisterServerEvent", Lua_RegisterNetEvent);
    lua_register(L_, "AddEventHandler", Lua_AddEventHandler);
    lua_register(L_, "RegisterCommand", Lua_RegisterCommand);
    lua_register(L_, "ExecuteCommand", Lua_ExecuteCommand);
    lua_register(L_, "ExecutePlayerCommand", Lua_ExecutePlayerCommand);
    lua_register(L_, "TriggerEvent", Lua_TriggerEvent);
    lua_register(L_, "TriggerClientEvent", Lua_TriggerClientEvent);
    lua_register(L_, "GetPlayers", Lua_GetPlayers);
    lua_register(L_, "GetPlayerName", Lua_GetPlayerName);
    lua_register(L_, "GetPlayerPing", Lua_GetPlayerPing);
    lua_register(L_, "GetPlayerPosition", Lua_GetPlayerPosition);
    lua_register(L_, "SetPlayerPosition", Lua_SetPlayerPosition);
    lua_register(L_, "SetPlayerHealth", Lua_SetPlayerHealth);
    lua_register(L_, "CreateVehicle", Lua_CreateVehicle);
    lua_register(L_, "GetVehicle", Lua_GetVehicle);
    lua_register(L_, "SetWeather", Lua_SetWeather);
    lua_register(L_, "SetTime", Lua_SetTime);
    lua_register(L_, "CreateThread", Lua_CreateThread);
    lua_register(L_, "Wait", Lua_Wait);
    lua_register(L_, "CancelEvent", Lua_CancelEvent);
    lua_register(L_, "WasEventCanceled", Lua_WasEventCanceled);
    lua_register(L_, "GetCurrentResourceName", Lua_GetCurrentResourceName);
    lua_register(L_, "DropPlayer", Lua_DropPlayer);
    lua_register(L_, "GetPlayerEndpoint", Lua_GetPlayerEndpoint);
    lua_register(L_, "GetPlayerEP", Lua_GetPlayerEndpoint);
    lua_register(L_, "GetNumPlayerIndices", Lua_GetNumPlayerIndices);
    lua_register(L_, "LoadResourceFile", Lua_LoadResourceFile);
    lua_register(L_, "SaveResourceFile", Lua_SaveResourceFile);
    lua_register(L_, "SetTimeout", Lua_SetTimeout);
    lua_register(L_, "SetGameType", Lua_SetGameType);
    lua_register(L_, "SetMapName", Lua_SetMapName);
    lua_register(L_, "GetHostId", Lua_GetHostId);
    lua_register(L_, "GetInvokingResource", Lua_GetInvokingResource);
    lua_register(L_, "GetPlayerGuid", Lua_GetPlayerGuid);
    lua_register(L_, "GetPlayerIdentifiers", Lua_GetPlayerIdentifiers);
    lua_register(L_, "StartResource", Lua_StartResource);
    lua_register(L_, "StopResource", Lua_StopResource);
    lua_register(L_, "RestartResource", Lua_RestartResource);
    lua_register(L_, "ExecuteCommand", Lua_ExecuteCommand);
    lua_register(L_, "GetResourceState", Lua_GetResourceState);
    lua_register(L_, "SetPlayerRoutingBucket", Lua_SetPlayerRoutingBucket);
    lua_register(L_, "GetPlayerRoutingBucket", Lua_GetPlayerRoutingBucket);
    lua_register(L_, "SetEntityRoutingBucket", Lua_SetEntityRoutingBucket);
    lua_register(L_, "GetEntityRoutingBucket", Lua_GetEntityRoutingBucket);
    lua_register(L_, "__fourmSetStateBag", Lua_SetStateBagRaw);
    lua_register(L_, "__fourmGetStateBag", Lua_GetStateBagRaw);
    lua_register(L_, "AddStateBagChangeHandler", Lua_AddStateBagChangeHandler);
    lua_register(L_, "RemoveStateBagChangeHandler", Lua_RemoveStateBagChangeHandler);
    lua_register(L_, "IsPlayerReplication", Lua_IsPlayerReplication);
    lua_register(L_, "SyncWorldPedState", Lua_SyncWorldPedState);
    lua_register(L_, "SyncWorldTrafficState", Lua_SyncWorldTrafficState);
    lua_register(L_, "RemoveWorldEntity", Lua_RemoveWorldEntity);

    // Global json library (compatible with CitizenMP / dkjson)
    lua_newtable(L_);
    lua_pushcfunction(L_, Lua_JsonEncode); lua_setfield(L_, -2, "encode");
    lua_pushcfunction(L_, Lua_JsonDecode); lua_setfield(L_, -2, "decode");
    lua_setglobal(L_, "json");

    // Global exports table, NeoLua-compatible io.close(nil), Split, and CitizenMP helpers
    luaL_dostring(L_, R"lua(
        exports = exports or {}
        function Split(str, sep)
            if type(str) ~= "string" then return {} end
            sep = sep or "%s"
            local t = {}
            for s in string.gmatch(str, "([^" .. sep .. "]+)") do
                table.insert(t, s)
            end
            return t
        end
        function string:Split(sep)
            return Split(self, sep)
        end
        local _orig_io_close = io.close
        io.close = function(f)
            if f == nil then return true end
            return _orig_io_close(f)
        end
        function GetDataFromFile(path)
            local f = io.open(path, "r")
            if not f then return "" end
            local c = f:read("*a")
            f:close()
            return c or ""
        end
        function SaveDataToFile(path, data)
            local f = io.open(path, "w")
            if not f then return false end
            f:write(tostring(data or ""))
            f:close()
            return true
        end
        function GetInstanceId()
            return os.time()
        end
        function PerformHttpRequest(url, cb, method, data, headers)
            if type(cb) == "function" then
                cb(0, "", {})
            end
        end
        local function __MakeStateBag(bagName)
            local bag = {}
            function bag:set(key, value, replicated)
                if replicated == nil then replicated = true end
                __fourmSetStateBag(bagName, tostring(key), value, replicated)
            end
            function bag:get(key)
                return __fourmGetStateBag(bagName, tostring(key))
            end
            return setmetatable(bag, {
                __index = function(_, k)
                    return __fourmGetStateBag(bagName, tostring(k))
                end,
                __newindex = function(_, k, v)
                    __fourmSetStateBag(bagName, tostring(k), v, true)
                end
            })
        end
        GlobalState = __MakeStateBag("global")
        function Player(id)
            return { state = __MakeStateBag("player:" .. tostring(tonumber(id) or 0)) }
        end
        function Entity(netId)
            return { state = __MakeStateBag("entity:" .. tostring(tonumber(netId) or 0)) }
        end
    )lua");

    // Citizen namespace alias for FiveM/CitizenIV server script compatibility
    lua_newtable(L_);
    lua_pushcfunction(L_, Lua_CreateThread); lua_setfield(L_, -2, "CreateThread");
    lua_pushcfunction(L_, Lua_Wait); lua_setfield(L_, -2, "Wait");
    lua_pushcfunction(L_, Lua_SetTimeout); lua_setfield(L_, -2, "SetTimeout");
    lua_setglobal(L_, "Citizen");

    return true;
}

void ResourceManager::Shutdown() {
    threads_.clear();
    eventHandlers_.clear();
    commands_.clear();
    netEvents_.clear();
    stateBagHandlers_.clear();
    resources_.clear();
    if (L_) {
        lua_close(L_);
        L_ = nullptr;
    }
}

static std::string ThreadSource(lua_State* co,const std::string& owner) {
    lua_Debug info{};
    if(lua_gettop(co)>0 && lua_checkstack(co,1)) {
        lua_pushvalue(co,-1);
        if(lua_getinfo(co,">S",&info) && info.source)
            return owner+" "+std::string(info.source,info.srclen);
    }
    return owner;
}

void ResourceManager::AddThread(lua_State* co, int ref) {
    nextThreadWake_=0; ++threadGeneration_;
    threads_.push_back({ref, co, 0, false, currentLoadingResource_,ThreadSource(co,currentLoadingResource_)});
}

void ResourceManager::AddDelayedThread(lua_State* co, int ref, uint64_t delayMs) {
    nextThreadWake_=0; ++threadGeneration_;
    threads_.push_back({ref, co, UdpSocket::NowMs() + delayMs, false, currentLoadingResource_,ThreadSource(co,currentLoadingResource_)});
}

bool ResourceManager::ReadAnyResourceFile(const std::string& resourceName, const std::string& relPath, std::string& outBytes) const {
    if (relPath.find("..") != std::string::npos || relPath.empty()) return false;
    auto it = resources_.find(resourceName);
    if (it == resources_.end()) return false;
    std::filesystem::path fp = std::filesystem::path(it->second.rootDir) / relPath;
    std::ifstream f(fp, std::ios::binary);
    if (!f.is_open()) return false;
    outBytes.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return true;
}

void ResourceManager::AddEventHandler(const std::string& name, int ref) {
    eventHandlers_[name].push_back({currentLoadingResource_, ref});
}

void ResourceManager::RegisterNetEvent(const std::string& name) {
    netEvents_[name] = true;
}

void ResourceManager::RegisterCommand(const std::string& name, int ref) {
    commands_[name] = {currentLoadingResource_, ref};
}

uint32_t ResourceManager::AddStateBagChangeHandler(const std::string& keyFilter, const std::string& bagFilter, int ref) {
    uint32_t c = nextStateBagCookie_++;
    stateBagHandlers_.push_back({c, keyFilter, bagFilter, currentLoadingResource_, ref});
    return c;
}

bool ResourceManager::RemoveStateBagChangeHandler(uint32_t cookie) {
    for (size_t i = 0; i < stateBagHandlers_.size(); ++i) {
        if (stateBagHandlers_[i].cookie == cookie) {
            if (L_) luaL_unref(L_, LUA_REGISTRYINDEX, stateBagHandlers_[i].funcRef);
            stateBagHandlers_.erase(stateBagHandlers_.begin() + i);
            return true;
        }
    }
    return false;
}

void ResourceManager::DispatchStateBagChange(const std::string& bagName, const std::string& key,
                                           const std::string& valJson, bool replicated) {
    if (!L_ || stateBagHandlers_.empty()) return;
    auto handlers = stateBagHandlers_;
    nlohmann::json parsed = nlohmann::json::parse(valJson, nullptr, false);
    for (const auto& h : handlers) {
        if (!h.keyFilter.empty() && h.keyFilter != key) continue;
        if (!h.bagFilter.empty() && bagName.rfind(h.bagFilter, 0) != 0 && h.bagFilter != bagName) continue;
        lua_rawgeti(L_, LUA_REGISTRYINDEX, h.funcRef);
        lua_pushstring(L_, bagName.c_str());
        lua_pushstring(L_, key.c_str());
        if (!parsed.is_discarded() && !parsed.is_null()) PushJsonToLua(L_, parsed);
        else lua_pushnil(L_);
        lua_pushinteger(L_, 0);
        lua_pushboolean(L_, replicated ? 1 : 0);
        auto prev = currentLoadingResource_;
        currentLoadingResource_ = h.resourceName;
        if (lua_pcall(L_, 5, 0, 0) != LUA_OK) {
            Logger::Log(LogLevel::Error, "StateBag:" + h.resourceName, lua_tostring(L_, -1));
            lua_pop(L_, 1);
        }
        currentLoadingResource_ = prev;
    }
}

bool ResourceManager::ParseManifest(const std::string& manifestPath, ResourceManifest& out) {
    lua_State* mL = luaL_newstate();
    if (!mL) return false;
    luaL_openlibs(mL);

    const char* helper = R"lua(
        __manifest = { shared = {}, server = {}, client = {}, files = {}, data_files = {}, deps = {}, exports = {}, ui_page = "" }
        function fx_version(v) __manifest.fx_version = v end
        function resource_manifest_version(v) __manifest.fx_version = v end
        function game(g) __manifest.game = g end
        function games(g)
            if type(g) == "table" then __manifest.game = tostring(g[1] or "") else __manifest.game = tostring(g or "") end
        end
        function lua54(v) end
        function author(a) __manifest.author = a end
        function description(d) __manifest.description = d end
        function version(v) __manifest.version = v end
        function ui_page(p)
            if type(p) == "table" then
                __manifest.ui_page = tostring(p[1] or "")
            else
                __manifest.ui_page = tostring(p or "")
            end
        end
        function resource_type(t)
            return function(cfg)
                __manifest.resource_type = tostring(t or "")
            end
        end
        function loadscreen(p) end
        function replace_level_meta(p) end
        local function addList(dst, arg)
            if type(arg) == "table" then
                for _, v in ipairs(arg) do table.insert(dst, tostring(v)) end
            elseif type(arg) == "string" then
                table.insert(dst, arg)
            end
        end
        function shared_script(s) addList(__manifest.shared, s) end
        function shared_scripts(s) addList(__manifest.shared, s) end
        function server_script(s) addList(__manifest.server, s) end
        function server_scripts(s) addList(__manifest.server, s) end
        function client_script(s) addList(__manifest.client, s) end
        function client_scripts(s) addList(__manifest.client, s) end
        function file(s) addList(__manifest.files, s) end
        function files(s) addList(__manifest.files, s) end
        function map(s) addList(__manifest.files, s) end
        function export(s) addList(__manifest.exports, s) end
        function exports(s) addList(__manifest.exports, s) end
        function server_export(s) addList(__manifest.exports, s) end
        function data_file(dtype)
            return function(path)
                table.insert(__manifest.data_files, { dtype = tostring(dtype), path = tostring(path) })
            end
        end
        function dependency(d) addList(__manifest.deps, d) end
        function dependencies(d) addList(__manifest.deps, d) end
    )lua";

    if (luaL_dostring(mL, helper) != LUA_OK || luaL_dofile(mL, manifestPath.c_str()) != LUA_OK) {
        out.lastError = lua_tostring(mL, -1);
        lua_close(mL);
        return false;
    }

    lua_getglobal(mL, "__manifest");
    auto readStringField = [&](const char* key) -> std::string {
        lua_getfield(mL, -1, key);
        std::string v = lua_isstring(mL, -1) ? lua_tostring(mL, -1) : "";
        lua_pop(mL, 1);
        return v;
    };
    auto readListField = [&](const char* key, std::vector<std::string>& dst) {
        lua_getfield(mL, -1, key);
        if (lua_istable(mL, -1)) {
            int n = static_cast<int>(lua_rawlen(mL, -1));
            for (int i = 1; i <= n; ++i) {
                lua_rawgeti(mL, -1, i);
                if (lua_isstring(mL, -1)) dst.emplace_back(lua_tostring(mL, -1));
                lua_pop(mL, 1);
            }
        }
        lua_pop(mL, 1);
    };

    out.fxVersion = readStringField("fx_version");
    out.game = readStringField("game");
    out.uiPage = readStringField("ui_page");
    readListField("shared", out.sharedScripts);
    readListField("server", out.serverScripts);
    readListField("client", out.clientScripts);
    readListField("files", out.streamFiles);
    readListField("deps", out.dependencies);
    readListField("exports", out.serverExports);

    lua_getfield(mL, -1, "data_files");
    if (lua_istable(mL, -1)) {
        int n = static_cast<int>(lua_rawlen(mL, -1));
        for (int i = 1; i <= n; ++i) {
            lua_rawgeti(mL, -1, i);
            if (lua_istable(mL, -1)) {
                lua_getfield(mL, -1, "dtype");
                lua_getfield(mL, -2, "path");
                if (lua_isstring(mL, -2) && lua_isstring(mL, -1)) {
                    out.dataFiles.emplace_back(lua_tostring(mL, -2), lua_tostring(mL, -1));
                }
                lua_pop(mL, 2);
            }
            lua_pop(mL, 1);
        }
    }
    lua_pop(mL, 1);

    lua_close(mL);
    return true;
}

bool ResourceManager::RunScriptFile(const std::string& resourceName, const std::string& filePath) {
    if (!L_) return false;
    currentLoadingResource_ = resourceName;
    if (luaL_dofile(L_, filePath.c_str()) != LUA_OK) {
        const char* err = lua_tostring(L_, -1);
        Logger::Log(LogLevel::Error, "Resource:" + resourceName, err ? err : "Unknown Lua error");
        lua_pop(L_, 1);
        currentLoadingResource_.clear();
        return false;
    }
    currentLoadingResource_.clear();
    return true;
}

bool ResourceManager::EnsureResource(const std::string& resourcesRoot, const std::string& name) {
    auto existing = resources_.find(name);
    if (existing != resources_.end() && existing->second.loaded) {
        return true;
    }

    std::filesystem::path resDir = std::filesystem::path(resourcesRoot) / name;
    std::filesystem::path manifest = resDir / "fxmanifest.lua";
    if (!std::filesystem::exists(manifest)) {
        manifest = resDir / "__resource.lua";
    }
    if (!std::filesystem::exists(manifest) && std::filesystem::exists(resourcesRoot)) {
        // Search [category] subfolders (e.g. [gameplay]/betaguns)
        for (const auto& entry : std::filesystem::directory_iterator(resourcesRoot)) {
            if (entry.is_directory()) {
                std::string folder = entry.path().filename().string();
                if (!folder.empty() && folder.front() == '[' && folder.back() == ']') {
                    std::filesystem::path cand = entry.path() / name;
                    if (std::filesystem::exists(cand / "fxmanifest.lua")) {
                        resDir = cand;
                        manifest = cand / "fxmanifest.lua";
                        break;
                    }
                    if (std::filesystem::exists(cand / "__resource.lua")) {
                        resDir = cand;
                        manifest = cand / "__resource.lua";
                        break;
                    }
                }
            }
        }
    }
    if (!std::filesystem::exists(manifest)) {
        Logger::Log(LogLevel::Error, "Resource", "Missing fxmanifest.lua/__resource.lua for resource '" + name + "'");
        return false;
    }

    ResourceManifest m;
    m.name = name;
    m.rootDir = resDir.string();
    if (!ParseManifest(manifest.string(), m)) {
        Logger::Log(LogLevel::Error, "Resource", "Manifest error in '" + name + "': " + m.lastError);
        m.failed = true;
        resources_[name] = m;
        return false;
    }

    for (const auto& dep : m.dependencies) {
        if (!EnsureResource(resourcesRoot, dep)) {
            Logger::Log(LogLevel::Error, "Resource", "Dependency '" + dep + "' failed for '" + name + "'");
            m.failed = true;
            resources_[name] = m;
            return false;
        }
    }

    bool ok = true;
    for (const auto& s : m.sharedScripts) {
        ok &= RunScriptFile(name, (resDir / s).string());
    }
    for (const auto& s : m.serverScripts) {
        ok &= RunScriptFile(name, (resDir / s).string());
    }

    m.loaded = ok;
    m.failed = !ok;

    bool cacheDirty = false;
    size_t cacheHits = 0, cacheMisses = 0;
    {
        std::lock_guard<std::mutex> lk(g_hashCacheMutex);
        EnsureHashCacheLoaded(std::filesystem::path(resourcesRoot));
    }

    auto indexStreamEntry = [&](const std::string& relPath, const std::string& kind, const std::string& dataType) {
        if (relPath.find("..") != std::string::npos) return;
        std::string normRel = relPath;
        std::replace(normRel.begin(), normRel.end(), '\\', '/');
        for (const auto& existing : m.streamedEntries) {
            if (existing.relativePath == normRel) return;
        }
        std::string ext = std::filesystem::path(normRel).extension().string();
        for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (kind == "stream_file" || kind == "data_file") {
            if (ext == ".img" || ext == ".rpf" || ext == ".wdr" ||
                ext == ".wdd" || ext == ".wbn" || ext == ".wbd" ||
                ext == ".ipl") {
                return; // Skip heavy map/archive binaries; stream custom .wft/.wtd, vehicle metadata (.ide/.dat/.xml) & UI assets
            }
        }
        std::filesystem::path fp = resDir / normRel;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(fp, ec)) return;
        uint64_t fsize = std::filesystem::file_size(fp, ec);
        if (ec) return;
        auto mtime = std::filesystem::last_write_time(fp, ec);
        int64_t mtimeTicks = ec ? 0 : static_cast<int64_t>(mtime.time_since_epoch().count());

        std::string cacheKey = name + "/" + normRel;
        {
            std::lock_guard<std::mutex> lk(g_hashCacheMutex);
            auto it = g_hashCache.find(cacheKey);
            if (it != g_hashCache.end() && it->second.size == fsize && it->second.mtimeTicks == mtimeTicks && it->second.hash != 0) {
                m.streamedEntries.push_back({normRel, kind, dataType, static_cast<size_t>(fsize), it->second.hash});
                ++cacheHits;
                return;
            }
        }

        // Cache miss: stream-hash in 64KB chunks (zero giant RAM allocation for large .wft/.wtd files).
        std::ifstream bf(fp, std::ios::binary);
        if (!bf.is_open()) return;
        uint64_t h = 14695981039346656037ULL;
        char buf[65536];
        bool checkedHeader = false;
        while (bf.good()) {
            bf.read(buf, sizeof(buf));
            std::streamsize got = bf.gcount();
            if (got <= 0) break;
            if (!checkedHeader && (ext == ".wft" || ext == ".wtd")) {
                checkedHeader = true;
                if (got < 12 || buf[0] != 'R' || buf[1] != 'S' || buf[2] != 'C' || static_cast<unsigned char>(buf[3]) != 0x05) {
                    Logger::Log(LogLevel::Warn, "Resource",
                                "Invalid RSC5 header in '" + cacheKey + "' (may fail to load in GTA IV)");
                }
            }
            for (std::streamsize i = 0; i < got; ++i) {
                h ^= static_cast<unsigned char>(buf[i]);
                h *= 1099511628211ULL;
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_hashCacheMutex);
            g_hashCache[cacheKey] = {fsize, mtimeTicks, h};
        }
        cacheDirty = true;
        ++cacheMisses;
        m.streamedEntries.push_back({normRel, kind, dataType, static_cast<size_t>(fsize), h});
    };
    for (const auto& s : m.clientScripts) indexStreamEntry(s, "client_script", "");
    for (const auto& s : m.sharedScripts) indexStreamEntry(s, "shared_script", "");
    // Index ui_page BEFORE stream_file so files { 'html/index.html' } never shadows kind="ui_page"!
    if (!m.uiPage.empty()) indexStreamEntry(m.uiPage, "ui_page", "");
    for (const auto& s : m.streamFiles) indexStreamEntry(s, "stream_file", "");
    {
        std::error_code ec;
        std::filesystem::path streamDir = resDir / "stream";
        if (std::filesystem::exists(streamDir, ec) && std::filesystem::is_directory(streamDir, ec)) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(streamDir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                std::string ext = entry.path().extension().string();
                for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ext == ".wft" || ext == ".wtd") {
                    std::string rel = std::filesystem::relative(entry.path(), resDir, ec).generic_string();
                    if (!ec && !rel.empty()) indexStreamEntry(rel, "stream_file", "");
                }
            }
        }
    }
    for (const auto& [dtype, path] : m.dataFiles) indexStreamEntry(path, "data_file", dtype);
    if (cacheDirty) {
        std::lock_guard<std::mutex> lk(g_hashCacheMutex);
        SaveHashCacheLocked();
    }

    // Build encrypted .fpack bundle in cache/packs/<name>.fpack for client scripts, UI & metadata
    // whenever files change or the pack does not exist yet (keeps .wft/.wtd loose for native fourm_addons.img).
    {
        std::filesystem::path serverRoot = std::filesystem::path(resourcesRoot).parent_path();
        if (serverRoot.empty()) serverRoot = ".";
        std::filesystem::path packPath = serverRoot / "cache" / "packs" / (name + ".fpack");
        std::error_code ec;
        if (cacheDirty || !std::filesystem::exists(packPath, ec)) {
            std::vector<fourm::pack::PackInputEntry> packEntries;
            for (const auto& se : m.streamedEntries) {
                std::string ext = std::filesystem::path(se.relativePath).extension().string();
                for (char& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                if (ext == ".wft" || ext == ".wtd") continue;
                std::ifstream pf(resDir / se.relativePath, std::ios::binary);
                if (!pf.is_open()) continue;
                std::string data((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
                packEntries.push_back({se.relativePath, std::move(data), se.fnv1a64});
            }
            if (!packEntries.empty()) {
                fourm::pack::WriteEncryptedPack(packPath, name, packEntries);
            }
        }
    }

    // Register global exports[resourceName][fnName] wrappers
    if (!m.serverExports.empty() && L_) {
        lua_getglobal(L_, "exports");
        lua_newtable(L_);
        for (const auto& expName : m.serverExports) {
            lua_getglobal(L_, expName.c_str());
            if (lua_isfunction(L_, -1)) {
                lua_setfield(L_, -2, expName.c_str());
            } else {
                lua_pop(L_, 1);
            }
        }
        lua_setfield(L_, -2, name.c_str());
        lua_pop(L_, 1);
    }

    resources_[name] = m;
    if (ok) {
        Logger::Log(LogLevel::Info, "Resource", "Started resource '" + name + "' (" + std::to_string(m.streamedEntries.size()) + " client/stream files)");
        DispatchServerEvent("onResourceStart", INVALID_PLAYER_ID, "[\"" + name + "\"]");
        if (runtimeHotReload_) {
            server_.BroadcastResourceControl(1, name);
        }
    }
    return ok;
}

bool ResourceManager::StopResource(const std::string& name) {
    auto it = resources_.find(name);
    if (it == resources_.end() || !it->second.loaded) return false;

    for (auto& [ev, vec] : eventHandlers_) {
        vec.erase(std::remove_if(vec.begin(), vec.end(), [&](const LuaCallback& cb) {
            if (cb.resourceName == name && L_) {
                luaL_unref(L_, LUA_REGISTRYINDEX, cb.funcRef);
                return true;
            }
            return false;
        }), vec.end());
    }
    for (auto cit = commands_.begin(); cit != commands_.end();) {
        if (cit->second.resourceName == name) {
            if (L_) luaL_unref(L_, LUA_REGISTRYINDEX, cit->second.funcRef);
            cit = commands_.erase(cit);
        } else {
            ++cit;
        }
    }

    for (auto& thread : threads_) {
        if (thread.owner == name) thread.finished = true;
    }
    it->second.loaded = false;
    Logger::Log(LogLevel::Info, "Resource", "Stopped resource '" + name + "'");
    if (runtimeHotReload_) {
        server_.BroadcastResourceControl(0, name);
    }
    return true;
}

bool ResourceManager::RestartResource(const std::string& resourcesRoot, const std::string& name) {
    StopResource(name);
    return EnsureResource(resourcesRoot, name);
}

void ResourceManager::Tick(uint64_t nowMs) {
    if (!L_) return;
    if (nowMs < nextThreadWake_) return;
    auto generation=threadGeneration_;
    uint64_t nextWake=UINT64_MAX;
    size_t remaining = threads_.size();
    for (size_t i = 0; remaining > 0 && i < threads_.size(); --remaining) {
        // A resumed script can append threads and reallocate the vector.
        auto th = threads_[i];
        if (th.finished) {
            luaL_unref(L_, LUA_REGISTRYINDEX, th.ref);
            threads_.erase(threads_.begin() + i);
            continue;
        }
        if (nowMs < th.wakeAtMs) {
            nextWake=std::min(nextWake,th.wakeAtMs);
            ++i;
            continue;
        }
        int nres = 0;
        auto previous = currentLoadingResource_;
        currentLoadingResource_ = th.owner;
        auto start=std::chrono::steady_clock::now();
        int status = lua_resume(th.co, L_, 0, &nres);
        auto us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-start).count());
        auto& cost=luaCosts_[th.profileName.empty() ? th.owner : th.profileName];
        ++cost.calls; cost.micros+=us; cost.worst=std::max(cost.worst,us);
        currentLoadingResource_ = previous;
        if (status == LUA_YIELD) {
            lua_Integer waitMs = (nres > 0 && lua_isinteger(th.co, -1)) ? lua_tointeger(th.co, -1) : 0;
            lua_pop(th.co, nres);
            threads_[i].wakeAtMs = nowMs + static_cast<uint64_t>(waitMs > 0 ? waitMs : 16);
            nextWake=std::min(nextWake,threads_[i].wakeAtMs);
            ++i;
        } else {
            if (status != LUA_OK) {
                const char* err = lua_tostring(th.co, -1);
                luaL_traceback(L_, th.co, err ? err : "Coroutine error", 0);
                Logger::Log(LogLevel::Error, "LuaThread:" + th.owner, lua_tostring(L_, -1));
                lua_pop(L_, 1);
            }
            luaL_unref(L_, LUA_REGISTRYINDEX, th.ref);
            threads_.erase(threads_.begin() + i);
        }
    }
    nextThreadWake_=generation==threadGeneration_ ? nextWake : 0;
    if (!profileSince_) profileSince_=nowMs;
    if(nowMs-profileSince_>=5000) {
        std::vector<std::pair<std::string,LuaCost>> costs(luaCosts_.begin(),luaCosts_.end());
        std::sort(costs.begin(),costs.end(),[](const auto& a,const auto& b){return a.second.micros>b.second.micros;});
        for(size_t j=0;j<std::min<size_t>(5,costs.size());j++) {
            const auto& [name,c]=costs[j];
            if(c.micros>=10000 || c.worst>=5000)
                Logger::Log(LogLevel::Info,"LuaPerf",name+" calls="+std::to_string(c.calls)+
                    " totalUs="+std::to_string(c.micros)+" worstUs="+std::to_string(c.worst));
        }
        luaCosts_.clear(); profileSince_=nowMs;
    }
}

namespace {
void PushJsonToLua(lua_State* L, const nlohmann::json& j, int depth) {
    if (depth > 24 || !lua_checkstack(L, 4)) {
        Logger::Log(LogLevel::Warn, "Event", "Lua argument nesting limit exceeded");
        lua_pushnil(L);
        return;
    }
    if (j.is_null()) lua_pushnil(L);
    else if (j.is_boolean()) lua_pushboolean(L, j.get<bool>() ? 1 : 0);
    else if (j.is_number_integer()) lua_pushinteger(L, j.get<int64_t>());
    else if (j.is_number_float()) lua_pushnumber(L, j.get<double>());
    else if (j.is_string()) {
        auto s = j.get<std::string>();
        lua_pushlstring(L, s.data(), s.size());
    } else if (j.is_array()) {
        lua_newtable(L);
        int idx = 1;
        for (const auto& item : j) {
            PushJsonToLua(L, item, depth + 1);
            lua_rawseti(L, -2, idx++);
        }
    } else if (j.is_object()) {
        lua_newtable(L);
        for (auto it = j.begin(); it != j.end(); ++it) {
            PushJsonToLua(L, it.value(), depth + 1);
            lua_setfield(L, -2, it.key().c_str());
        }
    }
}
} // namespace

bool ResourceManager::DispatchServerEvent(const std::string& eventName, uint16_t sourcePlayerId, const std::string& jsonArgs) {
    if (!L_) return false;
    auto it = eventHandlers_.find(eventName);
    if (it == eventHandlers_.end()) return false;

    nlohmann::json args = nlohmann::json::array();
    if (!jsonArgs.empty()) {
        try {
            args = nlohmann::json::parse(jsonArgs);
        } catch (const nlohmann::json::exception&) {
            Logger::Log(LogLevel::Warn, "Event", "Invalid JSON for " + eventName);
            return false;
        }
    }
    if (!args.is_array() || args.size() > 128 || !lua_checkstack(L_, static_cast<int>(args.size()) + 64)) {
        Logger::Log(LogLevel::Warn, "Event", "Invalid arguments for " + eventName);
        return false;
    }

    g_eventCanceled = false;
    lua_getglobal(L_, "source");
    int prevRef = luaL_ref(L_, LUA_REGISTRYINDEX);

    lua_pushinteger(L_, sourcePlayerId == INVALID_PLAYER_ID ? 0 : sourcePlayerId);
    lua_setglobal(L_, "source");

    auto handlers = it->second;
    for (const auto& cb : handlers) {
        if (sourcePlayerId != INVALID_PLAYER_ID && eventName != "playerDropped") {
            Server::ScriptPlayer player;
            if (!server_.GetScriptPlayer(sourcePlayerId, player) || player.dropping) break;
        }
        std::string prevRes = currentLoadingResource_;
        currentLoadingResource_ = cb.resourceName;
        lua_rawgeti(L_, LUA_REGISTRYINDEX, cb.funcRef);
        int argCount = 0;
        if (args.is_array()) {
            for (const auto& a : args) {
                PushJsonToLua(L_, a);
                argCount++;
            }
        }
        if (lua_pcall(L_, argCount, 0, 0) != LUA_OK) {
            const char* err = lua_tostring(L_, -1);
            Logger::Log(LogLevel::Error, "Event:" + eventName, err ? err : "Handler error");
            lua_pop(L_, 1);
        }
        currentLoadingResource_ = prevRes;
    }

    lua_rawgeti(L_, LUA_REGISTRYINDEX, prevRef);
    lua_setglobal(L_, "source");
    luaL_unref(L_, LUA_REGISTRYINDEX, prevRef);
    return g_eventCanceled;
}

bool ResourceManager::ExecuteCommand(uint16_t sourcePlayerId, const std::string& commandName, const std::vector<std::string>& args) {
    if (!L_) return false;
    auto it = commands_.find(commandName);
    if (it == commands_.end()) return false;

    lua_rawgeti(L_, LUA_REGISTRYINDEX, it->second.funcRef);
    lua_pushinteger(L_, sourcePlayerId == INVALID_PLAYER_ID ? 0 : sourcePlayerId);
    lua_newtable(L_);
    for (size_t i = 0; i < args.size(); ++i) {
        lua_pushstring(L_, args[i].c_str());
        lua_rawseti(L_, -2, static_cast<int>(i + 1));
    }
    if (lua_pcall(L_, 2, 0, 0) != LUA_OK) {
        const char* err = lua_tostring(L_, -1);
        Logger::Log(LogLevel::Error, "Command:" + commandName, err ? err : "Command error");
        lua_pop(L_, 1);
        return false;
    }
    return true;
}

std::vector<ResourceManifest> ResourceManager::ListResources() const {
    std::vector<ResourceManifest> out;
    out.reserve(resources_.size());
    for (const auto& [k, v] : resources_) out.push_back(v);
    return out;
}

std::string ResourceManager::BuildResourcesJson() const {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& [name, m] : resources_) {
        if (!m.loaded) continue;
        nlohmann::json files = nlohmann::json::array();
        for (const auto& f : m.streamedEntries) {
            files.push_back({
                {"path", f.relativePath},
                {"kind", f.kind},
                {"dataType", f.dataType},
                {"size", f.sizeBytes},
                {"hash", f.fnv1a64}
            });
        }
        std::filesystem::path packPath = g_hashCachePath.empty()
            ? std::filesystem::path("cache") / "packs" / (name + ".fpack")
            : g_hashCachePath.parent_path() / "packs" / (name + ".fpack");
        uint64_t packSize = 0, packHash = 0;
        std::error_code pec;
        if (std::filesystem::is_regular_file(packPath, pec)) {
            packSize = std::filesystem::file_size(packPath, pec);
            std::ifstream pf(packPath, std::ios::binary);
            if (pf.is_open()) {
                uint64_t h = 14695981039346656037ULL;
                char buf[65536];
                while (pf.good()) {
                    pf.read(buf, sizeof(buf));
                    std::streamsize got = pf.gcount();
                    for (std::streamsize i = 0; i < got; ++i) { h ^= static_cast<unsigned char>(buf[i]); h *= 1099511628211ULL; }
                }
                packHash = h;
            }
        }
        nlohmann::json entry = {
            {"name", name},
            {"game", m.game},
            {"files", files}
        };
        if (packSize > 0 && packHash != 0) {
            entry["packSize"] = packSize;
            entry["packHash"] = packHash;
        }
        arr.push_back(std::move(entry));
    }
    return arr.dump();
}

std::string ResourceManager::BuildSingleResourceJson(const std::string& name) const {
    auto it = resources_.find(name);
    if (it == resources_.end() || !it->second.loaded) return "{}";
    const auto& m = it->second;
    nlohmann::json files = nlohmann::json::array();
    for (const auto& f : m.streamedEntries) {
        files.push_back({
            {"path", f.relativePath},
            {"kind", f.kind},
            {"dataType", f.dataType},
            {"size", f.sizeBytes},
            {"hash", f.fnv1a64}
        });
    }
    nlohmann::json obj = {
        {"name", name},
        {"game", m.game},
        {"files", files}
    };
    return obj.dump();
}

bool ResourceManager::ReadStreamedFile(const std::string& resourceName, const std::string& relPath, std::string& outBytes) const {
    if (relPath.find("..") != std::string::npos || relPath.empty()) return false;
    auto it = resources_.find(resourceName);
    if (it == resources_.end() || !it->second.loaded) return false;

    if (relPath == "__pack__.fpack") {
        std::filesystem::path packPath = g_hashCachePath.empty()
            ? std::filesystem::path("cache") / "packs" / (resourceName + ".fpack")
            : g_hashCachePath.parent_path() / "packs" / (resourceName + ".fpack");
        std::ifstream pf(packPath, std::ios::binary);
        if (!pf.is_open()) return false;
        outBytes.assign((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
        return !outBytes.empty();
    }

    for (const auto& entry : it->second.streamedEntries) {
        if (entry.relativePath == relPath) {
            std::filesystem::path fp = std::filesystem::path(it->second.rootDir) / relPath;
            std::ifstream f(fp, std::ios::binary);
            if (!f.is_open()) return false;
            outBytes.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            return true;
        }
    }
    return false;
}

} // namespace fourm::server
