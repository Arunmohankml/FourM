#include "fourm_client/client_lua.hpp"
#include "fourm_client/gtaiv_adapter.hpp"
#include "fourm/udp_socket.hpp"
#include "fourm/packfile.hpp"
#include "nlohmann/json.hpp"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstring>
#include <chrono>
#include <array>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace fs = std::filesystem;

namespace fourm::client {

namespace {

enum class MarkerKind : int {
    PtrInt = 1,
    PtrFloat = 2,
    PtrVector = 3,
    ReturnAnyway = 4,
    ResultInt = 5,
    ResultFloat = 6,
    ResultString = 7,
    ResultVector = 8,
};

struct LuaNativeMarker {
    MarkerKind kind;
    union {
        int32_t iVal;
        float fVal;
        float vec[3];
    } data{};
};

ClientLuaRuntime* GetCLR(lua_State* L) {
    lua_getfield(L, LUA_REGISTRYINDEX, "__fourm_clr");
    auto* clr = static_cast<ClientLuaRuntime*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return clr;
}

int PushMarker(lua_State* L, MarkerKind kind, int32_t iv = 0, float fv = 0.0f) {
    auto* m = static_cast<LuaNativeMarker*>(lua_newuserdata(L, sizeof(LuaNativeMarker)));
    std::memset(m, 0, sizeof(LuaNativeMarker));
    m->kind = kind;
    if (kind == MarkerKind::PtrInt) m->data.iVal = iv;
    else if (kind == MarkerKind::PtrFloat) m->data.fVal = fv;
    luaL_getmetatable(L, "FourM.NativeMarker");
    lua_setmetatable(L, -2);
    return 1;
}

int Lua_PtrInt(lua_State* L) { return PushMarker(L, MarkerKind::PtrInt); }
int Lua_PtrFloat(lua_State* L) { return PushMarker(L, MarkerKind::PtrFloat); }
int Lua_PtrVec(lua_State* L) { return PushMarker(L, MarkerKind::PtrVector); }
int Lua_PtrIntInit(lua_State* L) { return PushMarker(L, MarkerKind::PtrInt, static_cast<int32_t>(luaL_optinteger(L, 1, 0))); }
int Lua_PtrFloatInit(lua_State* L) { return PushMarker(L, MarkerKind::PtrFloat, 0, static_cast<float>(luaL_optnumber(L, 1, 0.0))); }
int Lua_RetAnyway(lua_State* L) { return PushMarker(L, MarkerKind::ReturnAnyway); }
int Lua_ResInt(lua_State* L) { return PushMarker(L, MarkerKind::ResultInt); }
int Lua_ResFloat(lua_State* L) { return PushMarker(L, MarkerKind::ResultFloat); }
int Lua_ResString(lua_State* L) { return PushMarker(L, MarkerKind::ResultString); }
int Lua_ResVec(lua_State* L) { return PushMarker(L, MarkerKind::ResultVector); }

static bool SafeCallNative(NativeHandlerFn fn, NativeCallContext* ctx, DWORD& outCode) {
    outCode = 0;
    __try {
        fn(ctx);
        ctx->FinishVectors();
        return true;
    } __except (outCode = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static bool s_framePrevKey[256] = {};
static bool s_frameJustPressed[256] = {};
static UINT s_dikToVk[256] = {};
static bool s_dikTableInit = false;

static UINT DikToVkRaw(uint32_t dik) {
    switch (dik) {
        case 200: return VK_UP;
        case 208: return VK_DOWN;
        case 203: return VK_LEFT;
        case 205: return VK_RIGHT;
        case 156: return VK_RETURN;
        case 211: return VK_DELETE;
        case 210: return VK_INSERT;
        case 199: return VK_HOME;
        case 207: return VK_END;
        case 201: return VK_PRIOR;
        case 209: return VK_NEXT;
        case 157: return VK_RCONTROL;
        case 184: return VK_RMENU;
        default: {
            UINT sc = (dik >= 0x80u) ? (0xE000u | (dik & 0x7Fu)) : dik;
            UINT vk = MapVirtualKeyW(sc, MAPVK_VSC_TO_VK_EX);
            if (vk == 0) vk = MapVirtualKeyW(dik & 0x7Fu, MAPVK_VSC_TO_VK);
            return vk;
        }
    }
}

static UINT DikToVk(uint32_t dik) {
    if (!s_dikTableInit) {
        for (uint32_t d = 1; d < 256; ++d) s_dikToVk[d] = DikToVkRaw(d);
        s_dikTableInit = true;
    }
    return (dik < 256) ? s_dikToVk[dik] : 0;
}

static void RefreshFrameKeyEdges(bool allowInput) {
    if (!s_dikTableInit) DikToVk(1);
    if (!allowInput) {
        std::memset(s_frameJustPressed, 0, sizeof(s_frameJustPressed));
        std::memset(s_framePrevKey, 0, sizeof(s_framePrevKey));
        return;
    }
    for (uint32_t dik = 1; dik < 256; ++dik) {
        UINT vk = s_dikToVk[dik];
        bool down = (vk != 0) && ((GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0);
        s_frameJustPressed[dik] = (down && !s_framePrevKey[dik]);
        s_framePrevKey[dik] = down;
    }
}

static uint32_t JenkinsHashLower(const char* s) {
    uint32_t hash = 0;
    if (s) {
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
            unsigned char c = (*p >= 'A' && *p <= 'Z') ? static_cast<unsigned char>(*p + 32) : *p;
            hash += c;
            hash += (hash << 10);
            hash ^= (hash >> 6);
        }
        hash += (hash << 3);
        hash ^= (hash >> 11);
        hash += (hash << 15);
    }
    return hash;
}

int Lua_InvokeNative(lua_State* L) {
    uint32_t hash = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    auto* clr = GetCLR(L);
    if (!clr) return 0;

    // Avoid engine transitions for high-frequency numeric proximity checks.
    if (hash == 0x23F772E7 || hash == 0x687107CA || hash == 0x4674049B || hash == 0x69AE0805) {
        const int dimensions = hash == 0x687107CA ? 2 : 3;
        double squared = 0;
        for (int i = 2; i < 2 + dimensions; ++i) {
            if (!lua_isnumber(L,i) || !lua_isnumber(L,i+dimensions)) return 0;
            double delta = lua_tonumber(L,i) - lua_tonumber(L,i+dimensions);
            squared += delta*delta;
        }
        lua_pushnumber(L, hash == 0x69AE0805 ? squared : std::sqrt(squared));
        return 1;
    }
    // Intercept CFX/CitizenIV runtime natives before GTA IV native lookup
    if (hash == 0x266716AC) { // Wait(timeMS) - NEVER call raw GTA IV VM WAIT from Lua!
        if (!lua_isyieldable(L)) {
            return 0;
        }
        lua_Integer ms = luaL_optinteger(L, 2, 0);
        lua_pushinteger(L, ms < 0 ? 0 : ms);
        return lua_yield(L, 1);
    }
    if (hash == 0x232F1A85) { // ChangePlayerModel(playerIndex, model) - validate & guard before native call
        if (lua_gettop(L) < 3) return 0;
        uint32_t modelHash = 0;
        if (lua_type(L, 3) == LUA_TSTRING) modelHash = JenkinsHashLower(lua_tostring(L, 3));
        else if (lua_isnumber(L, 3)) modelHash = static_cast<uint32_t>(lua_tointeger(L, 3));
        if (!modelHash || modelHash == 0x6F0783F5u) return 0; // Block invalid or Niko SP model
        uint32_t ped = clr->Adapter().GetLocalPedHandle();
        if (!ped) return 0;
        auto callCheck1 = [&](uint32_t nh, uint32_t arg0) -> int {
            auto nfn = clr->Adapter().ResolveNative(nh);
            if (!nfn) return 0;
            uint32_t rb[4] = {}, a[1] = {arg0};
            NativeCallContext c{}; c.returnVal = rb; c.argCount = 1; c.args = a;
            DWORD sc = 0;
            return (SafeCallNative(nfn, &c, sc) && rb[0] != 0) ? 1 : 0;
        };
        if (callCheck1(0x71184DA3, ped)) return 0; // Do not swap while inside a vehicle
        if (!callCheck1(0x771C2838, modelHash) || !callCheck1(0x0E2438E5, modelHash)) return 0;
        if (!callCheck1(0x4E61480A, modelHash)) {
            if (auto fnReq = clr->Adapter().ResolveNative(0x502B5185)) {
                uint32_t rb[4] = {}, a[1] = {modelHash};
                NativeCallContext c{}; c.returnVal = rb; c.argCount = 1; c.args = a;
                DWORD sc = 0; SafeCallNative(fnReq, &c, sc);
            }
            return 0;
        }
        if (auto fnChange = clr->Adapter().ResolveNative(0x232F1A85)) {
            uint32_t rb[4] = {}, a[2] = {0u, modelHash};
            NativeCallContext c{}; c.returnVal = rb; c.argCount = 2; c.args = a;
            DWORD sc = 0;
            if (SafeCallNative(fnChange, &c, sc)) {
                uint32_t newPed = clr->Adapter().GetLocalPedHandle();
                if (newPed) {
                    if (auto fnDef = clr->Adapter().ResolveNative(0x4FB30DB6)) {
                        uint32_t drb[4] = {}, da[1] = {newPed};
                        NativeCallContext dc{}; dc.returnVal = drb; dc.argCount = 1; dc.args = da;
                        DWORD dsc = 0; SafeCallNative(fnDef, &dc, dsc);
                    }
                }
            }
        }
        return 0;
    }
    if (hash == 0x4E68316C || hash == 0x65DE621C || hash == 0x42D250A7) {
        // ForceLoadingScreen / DoScreenFadeOut / DoScreenFadeOutUnhacked - prevent black-screen lockups
        return 0;
    }
    if (hash == 0x62E319C6) { // GetPlayerId()
        lua_pushinteger(L, 0); // GTA local player slot, not the network ID.
        return 1;
    }
    if (hash == 0x570F5725) { // GetPlayerName(playerIndex)
        int pid = static_cast<int>(luaL_optinteger(L, 2, -1));
        if (pid <= 0 || pid == static_cast<int>(clr->LocalPlayerId())) {
            lua_pushstring(L, clr->LocalPlayerName().c_str());
        } else {
            std::string rname = clr->Adapter().GetRemotePlayerName(static_cast<uint16_t>(pid));
            if (rname.empty()) rname = "Player#" + std::to_string(pid);
            lua_pushstring(L, rname.c_str());
        }
        return 1;
    }
    if (hash == 0x4E237943) { // IsNetworkPlayerActive(playerIndex)
        int pid = static_cast<int>(luaL_optinteger(L, 2, -1));
        bool active = (pid == 0 ||
                       (pid > 0 && pid != static_cast<int>(clr->LocalPlayerId()) &&
                        clr->Adapter().IsRemotePlayerActive(static_cast<uint16_t>(pid))));
        lua_pushboolean(L, active ? 1 : 0);
        return 1;
    }
    if (hash == 0x78608acb) { // SendNuiMessage(jsonString)
        const char* js = luaL_optstring(L, 2, "{}");
        if (clr->CanSendNuiMessage(clr->CurrentResource())) {
            clr->Nui().PostNuiMessage(clr->CurrentResource(), js ? js : "{}");
        }
        lua_pushboolean(L, 1);
        return 1;
    }
    if (hash == 0x5b98ae30) { // SetNuiFocus(hasFocus, hasCursor)
        bool hf = lua_toboolean(L, 2) != 0;
        bool hc = lua_gettop(L) >= 3 ? (lua_toboolean(L, 3) != 0) : hf;
        clr->SetNuiFocusFromResource(clr->CurrentResource(), hf, hc);
        return 0;
    }
    if (hash == 0x12AE0E27) { // IsPlayerDead(playerIndex) - avoid GTA IV 1.0.7.0 SEH crash
        int pid = static_cast<int>(luaL_optinteger(L, 2, 0));
        bool dead = false;
        if (pid <= 0 || pid == static_cast<int>(clr->LocalPlayerId())) {
            uint32_t ped = clr->Adapter().GetLocalPedHandle();
            if (ped) {
                NativeHandlerFn fnDead = clr->Adapter().ResolveNative(0x6A6B4F18); // IS_CHAR_DEAD
                if (fnDead) {
                    uint32_t rArgs[1] = {ped};
                    uint32_t rRet[4] = {};
                    NativeCallContext rCtx{rRet, 1, rArgs};
                    DWORD dc = 0;
                    if (SafeCallNative(fnDead, &rCtx, dc)) dead = (rRet[0] != 0);
                }
            }
        }
        lua_pushboolean(L, dead ? 1 : 0);
        return 1;
    }
    if (hash == 0x0ECB2DEE) { // GetMousePosition() -> x, y in [0..1]
        float nx = 0.5f, ny = 0.5f;
        HWND hwnd = static_cast<HWND>(clr->Adapter().GetGameWindowHandle());
        if (hwnd) {
            POINT pt{};
            RECT rc{};
            if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt) && GetClientRect(hwnd, &rc)) {
                int w = rc.right - rc.left;
                int h = rc.bottom - rc.top;
                if (w > 0 && h > 0) {
                    nx = static_cast<float>(pt.x) / static_cast<float>(w);
                    ny = static_cast<float>(pt.y) / static_cast<float>(h);
                    if (nx < 0.0f) nx = 0.0f; else if (nx > 1.0f) nx = 1.0f;
                    if (ny < 0.0f) ny = 0.0f; else if (ny > 1.0f) ny = 1.0f;
                }
            }
        }
        lua_pushnumber(L, nx);
        lua_pushnumber(L, ny);
        return 2;
    }
    uint64_t cachedTickNow = 0;
    static thread_local uint64_t s_cachedFgAtMs = 0;
    static thread_local bool s_cachedAllowInput = true;
    static thread_local HWND s_cachedHwnd = nullptr;
    if (hash == 0x27323E51 || hash == 0x39E600D0 || hash == 0x540D127D || hash == 0x5FA96262) {
        cachedTickNow = GetTickCount64();
        HWND hwnd = static_cast<HWND>(clr->Adapter().GetGameWindowHandle());
        if (hwnd != s_cachedHwnd || (cachedTickNow - s_cachedFgAtMs) >= 16) {
            s_cachedHwnd = hwnd;
            s_cachedFgAtMs = cachedTickNow;
            HWND fg = GetForegroundWindow();
            HWND ov = clr->Nui().GetOverlayHwnd();
            HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
            bool sameApp = (fg != nullptr) && (fg == hwnd || fg == ov || (root && fg == root));
            s_cachedAllowInput = (sameApp && !clr->Adapter().IsInputCaptured() && !clr->Nui().HasFocus());
        }
    }
    if (hash == 0x27323E51 || hash == 0x39E600D0) { // IsMouseButtonJustPressed / IsMouseButtonPressed
        int btn = static_cast<int>(luaL_optinteger(L, 2, 1));
        int vk = (btn == 2) ? VK_RBUTTON : ((btn == 3) ? VK_MBUTTON : VK_LBUTTON);
        bool down = s_cachedAllowInput && ((GetAsyncKeyState(vk) & 0x8000) != 0);
        if (hash == 0x27323E51) {
            static bool s_prevMouse[4] = {};
            int idx = (btn >= 0 && btn < 4) ? btn : 0;
            bool just = (down && !s_prevMouse[idx]);
            s_prevMouse[idx] = down;
            lua_pushboolean(L, just ? 1 : 0);
        } else {
            lua_pushboolean(L, down ? 1 : 0);
        }
        return 1;
    }
    if (hash == 0x51870C68) { // GetMouseWheel
        lua_pushinteger(L, 0);
        return 1;
    }
    if (hash == 0x540D127D || hash == 0x5FA96262) { // IsGameKeyboardKeyJustPressed / IsGameKeyboardKeyPressed (DIK scancode)
        uint32_t dik = static_cast<uint32_t>(luaL_optinteger(L, 2, 0));
        bool down = false;
        if (s_cachedAllowInput && dik > 0 && dik < 256) {
            UINT vk = DikToVk(dik);
            if (vk != 0) down = ((GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0);
        }
        if (hash == 0x540D127D) {
            clr->RequireNextFrame();
            bool just = (dik > 0 && dik < 256) ? s_frameJustPressed[dik] : false;
            lua_pushboolean(L, just ? 1 : 0);
        } else {
            lua_pushboolean(L, down ? 1 : 0);
        }
        return 1;
    }
    if (hash == 0xe5e9ebbb) { // GetCurrentResourceName()
        lua_pushstring(L, clr->CurrentResource().c_str());
        return 1;
    }
    if (hash == 0xcd03cda9) { // RegisterNuiCallbackType(name)
        return 0;
    }
    if (hash == 0x91310870) { // TriggerEventInternal(name, payload, len)
        const char* ev = luaL_optstring(L, 2, "");
        const char* payload = luaL_optstring(L, 3, "[]");
        clr->DispatchNetEvent(ev ? ev : "", payload ? payload : "[]");
        return 0;
    }
    if (hash == 0x7fdd1128) { // TriggerServerEventInternal(name, payload, len)
        const char* ev = luaL_optstring(L, 2, "");
        const char* payload = luaL_optstring(L, 3, "[]");
        clr->SendToServer(ev ? ev : "", payload ? payload : "[]");
        return 0;
    }
    if (hash == 0xbdba226f) { // GetNuiCursorPosition()
        POINT pt{};
        if (GetCursorPos(&pt)) {
            HWND hwnd = static_cast<HWND>(clr->Adapter().GetGameWindowHandle());
            if (hwnd) ScreenToClient(hwnd, &pt);
        }
        lua_pushinteger(L, pt.x);
        lua_pushinteger(L, pt.y);
        return 2;
    }
    if (hash == 0x87ecdb1b) { // GetHudPosition(hudName)
        lua_pushnumber(L, 0.015);
        lua_pushnumber(L, 0.78);
        return 2;
    }
    if (hash == 0x38418be0) { // GetHudSize(hudName)
        lua_pushnumber(L, 0.15);
        lua_pushnumber(L, 0.18);
        return 2;
    }
    if (hash == 0x0776e864) { // GetNumResourceMetadata
        lua_pushinteger(L, 0);
        return 1;
    }
    if (hash == 0x964bab1d) { // GetResourceMetadata
        lua_pushnil(L);
        return 1;
    }
    if (hash == 0x89315432 || hash == 0x9dba67f2) { // SetLoadingText / SafeguardDisconnect
        return 0;
    }
    if (hash == 0x4d97bcc7) { // GetPlayerServerId(player)
        int pid = static_cast<int>(luaL_optinteger(L, 2, 0));
        if (pid <= 0) pid = static_cast<int>(clr->LocalPlayerId());
        lua_pushinteger(L, pid);
        return 1;
    }
    if (hash == 0x344ea166) { // GetPlayerFromServerId(serverId)
        int sid = static_cast<int>(luaL_optinteger(L, 2, 0));
        if (sid == static_cast<int>(clr->LocalPlayerId())) {
            lua_pushinteger(L, 0);
        } else if (sid > 0 && clr->Adapter().IsRemotePlayerActive(static_cast<uint16_t>(sid))) {
            lua_pushinteger(L, sid);
        } else {
            lua_pushinteger(L, -1);
        }
        return 1;
    }
    if (hash == 0x511454A9) { // GET_PLAYER_CHAR(playerIdx, pPed)
        int pidx = static_cast<int>(luaL_optinteger(L, 2, 0));
        if (pidx > 0 && pidx != static_cast<int>(clr->LocalPlayerId())) {
            uint32_t rped = clr->Adapter().GetRemotePedHandle(static_cast<uint16_t>(pidx));
            lua_pushinteger(L, static_cast<lua_Integer>(rped));
            return 1;
        }
    }

    // Texture readiness is reported by the engine. Use the guarded path
    // below for both requests and queries, even on repeated calls.
    if (hash == 0x7B173ED2) { // SetNetworkWalkModeEnabled (no-op in FourM)
        return 0;
    }
    // Immediate-mode draws must be issued on every game frame, including at 120 Hz.
    switch (hash) {
    case 0x6ADD40EC: case 0x22417905: case 0x4BD4248E: case 0x7CB404D4:
    case 0x58C41E8F: case 0x2D1D17C9: case 0x3B2526E3: case 0x661B239A:
        clr->RequireNextFrame();
        break;
    }
    if (hash == 0x6ADD40EC && (!lua_isinteger(L, 2) || lua_tointeger(L, 2) == 0)) {
        static std::unordered_set<std::string> s_drawSpriteWarned;
        if (s_drawSpriteWarned.insert(clr->CurrentResource()).second) {
            GTAIVAdapter::Log("[Native] DrawSprite skipped: invalid texture in " + clr->CurrentResource());
        }
        return 0;
    }
    NativeHandlerFn fn = clr->Adapter().ResolveNative(hash);
    if (!fn) return 0;

    int top = lua_gettop(L);
    uint32_t rawArgs[32] = {};
    uint32_t argIdx = 0;

    struct OutSlot {
        MarkerKind kind;
        int32_t iBuf[4] = {};
        float fBuf[4] = {};
    };
    std::array<OutSlot,32> outSlots{};
    size_t slotCount=0;

    bool returnAnyway = false;
    MarkerKind resultType = MarkerKind::PtrInt; // unused unless set
    bool hasExplicitResult = false;

    for (int i = 2; i <= top && argIdx < 32; ++i) {
        int t = lua_type(L, i);
        if (t == LUA_TUSERDATA) {
            auto* m = static_cast<LuaNativeMarker*>(luaL_testudata(L, i, "FourM.NativeMarker"));
            if (m) {
                if (m->kind == MarkerKind::ReturnAnyway) {
                    returnAnyway = true;
                } else if (m->kind == MarkerKind::ResultInt || m->kind == MarkerKind::ResultFloat ||
                           m->kind == MarkerKind::ResultString || m->kind == MarkerKind::ResultVector) {
                    hasExplicitResult = true;
                    resultType = m->kind;
                } else if (m->kind == MarkerKind::PtrInt) {
                    outSlots[slotCount++].kind=MarkerKind::PtrInt;
                    outSlots[slotCount-1].iBuf[0] = m->data.iVal;
                    rawArgs[argIdx++] = reinterpret_cast<uint32_t>(&outSlots[slotCount-1].iBuf[0]);
                } else if (m->kind == MarkerKind::PtrFloat) {
                    outSlots[slotCount++].kind=MarkerKind::PtrFloat;
                    outSlots[slotCount-1].fBuf[0] = m->data.fVal;
                    rawArgs[argIdx++] = reinterpret_cast<uint32_t>(&outSlots[slotCount-1].fBuf[0]);
                } else if (m->kind == MarkerKind::PtrVector) {
                    outSlots[slotCount++].kind=MarkerKind::PtrVector;
                    rawArgs[argIdx++] = reinterpret_cast<uint32_t>(&outSlots[slotCount-1].fBuf[0]);
                }
                continue;
            }
        }
        if (t == LUA_TNIL) {
            rawArgs[argIdx++] = 0;
        } else if (t == LUA_TBOOLEAN) {
            rawArgs[argIdx++] = lua_toboolean(L, i) ? 1 : 0;
        } else if (t == LUA_TNUMBER) {
            if (lua_isinteger(L, i)) {
                int32_t iv = static_cast<int32_t>(lua_tointeger(L, i));
                std::memcpy(&rawArgs[argIdx++], &iv, 4);
            } else {
                float fv = static_cast<float>(lua_tonumber(L, i));
                std::memcpy(&rawArgs[argIdx++], &fv, 4);
            }
        } else if (t == LUA_TSTRING) {
            const char* s = lua_tostring(L, i);
            bool isModelArg = ((hash == 0x502B5185 || hash == 0x4E61480A || hash == 0x771C2838 ||
                                hash == 0x0E2438E5 || hash == 0x00FA0E33) && argIdx == 0) ||
                              (hash == 0x6C403ACC && argIdx == 1);
            if (isModelArg && s) {
                rawArgs[argIdx++] = JenkinsHashLower(s);
            } else {
                rawArgs[argIdx++] = reinterpret_cast<uint32_t>(s);
            }
        } else {
            rawArgs[argIdx++] = 0;
        }
    }

    // Fast zero-handle guards to avoid GTA IV C0000005 SEH unwinds in Wait(0) loops
    if (argIdx > 0 && rawArgs[0] == 0) {
        switch (hash) {
            case 0x2B5C06E6: // GET_CHAR_COORDINATES
            case 0x2D432EAB: // GET_CAR_COORDINATES
            case 0x43475BB3: // GET_PED_BONE_POSITION
                lua_pushnumber(L, 0.0);
                lua_pushnumber(L, 0.0);
                lua_pushnumber(L, 0.0);
                return 3;
            case 0x71184DA3: // IS_CHAR_IN_ANY_CAR
            case 0x6A6B4F18: // IS_CHAR_DEAD
            case 0x1B067237: // GET_CAR_CHAR_IS_USING
            case 0x4B6C2256: // GET_CHAR_HEALTH
            case 0x057A3AC7: // GET_CHAR_HEADING
            case 0x5AB8289F: // GET_CURRENT_CHAR_WEAPON
            case 0x46803CFA: // GET_CAR_HEADING
            case 0x22457083: // GET_DRIVER_OF_CAR
            case 0x112E7FB1: // GET_CAR_SPEED_VECTOR
                lua_pushinteger(L, 0);
                return 1;
            default:
                break;
        }
    }

    uint32_t retBuf[4] = {};
    NativeCallContext ctx{};
    ctx.returnVal = retBuf;
    ctx.argCount = argIdx;
    ctx.args = rawArgs;
    DWORD sehCode = 0;
    if (!SafeCallNative(fn, &ctx, sehCode)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "[Native] SEH 0x%08lX invoking hash=0x%08X (res=%s)",
                      sehCode, hash, clr->CurrentResource().c_str());
        GTAIVAdapter::Log(buf);
        return 0;
    }

    // Track resource-owned native handles for clean live hot-reload/stop.
    switch (hash) {
    case 0x1A6203EA: // SET_PLAYER_CONTROL
        if (argIdx >= 2) {
            clr->Adapter().SetScriptControlLocked(rawArgs[1] == 0);
        }
        break;
    case 0x2F1D6843: // CREATE_CAR
        if (slotCount > 0 && outSlots[0].kind == MarkerKind::PtrInt && outSlots[0].iBuf[0] > 0) {
            clr->TrackResourceEntity(0, static_cast<uint32_t>(outSlots[0].iBuf[0]));
        }
        break;
    case 0x7F71342D: // DELETE_CAR
        if (slotCount > 0 && outSlots[0].kind == MarkerKind::PtrInt && outSlots[0].iBuf[0] > 0) {
            clr->UntrackResourceEntity(0, static_cast<uint32_t>(outSlots[0].iBuf[0]));
        } else if (argIdx > 0 && rawArgs[0] > 0) {
            clr->UntrackResourceEntity(0, rawArgs[0]);
        }
        break;
    case 0x4A673763: case 0x442B1C1D: case 0x2702274D: // CREATE_CHAR / CREATE_CHAR_INSIDE_CAR / CREATE_CHAR_AS_PASSENGER
        if (slotCount > 0 && outSlots[0].kind == MarkerKind::PtrInt && outSlots[0].iBuf[0] > 0) {
            clr->TrackResourceEntity(1, static_cast<uint32_t>(outSlots[0].iBuf[0]));
        }
        break;
    case 0x0E3B49BF: // DELETE_CHAR
        if (slotCount > 0 && outSlots[0].kind == MarkerKind::PtrInt && outSlots[0].iBuf[0] > 0) {
            clr->UntrackResourceEntity(1, static_cast<uint32_t>(outSlots[0].iBuf[0]));
        } else if (argIdx > 0 && rawArgs[0] > 0) {
            clr->UntrackResourceEntity(1, rawArgs[0]);
        }
        break;
    case 0x4DE152A0: case 0x75C51A26: // CREATE_OBJECT / CREATE_OBJECT_NO_OFFSET
        if (slotCount > 0 && outSlots[0].kind == MarkerKind::PtrInt && outSlots[0].iBuf[0] > 0) {
            clr->TrackResourceEntity(2, static_cast<uint32_t>(outSlots[0].iBuf[0]));
        }
        break;
    case 0x62FE6290: // DELETE_OBJECT
        if (slotCount > 0 && outSlots[0].kind == MarkerKind::PtrInt && outSlots[0].iBuf[0] > 0) {
            clr->UntrackResourceEntity(2, static_cast<uint32_t>(outSlots[0].iBuf[0]));
        } else if (argIdx > 0 && rawArgs[0] > 0) {
            clr->UntrackResourceEntity(2, rawArgs[0]);
        }
        break;
    case 0x6D21564D: case 0x19A64C5D: case 0x7C671162: case 0x3E7D3074:
    case 0x2C1B52CE: case 0x70CC1487: case 0x04F567FB: case 0x21804D1A: case 0x4CA708B9: // ADD_BLIP_*
        if (slotCount > 0 && outSlots[slotCount - 1].kind == MarkerKind::PtrInt && outSlots[slotCount - 1].iBuf[0] > 0) {
            clr->TrackResourceEntity(3, static_cast<uint32_t>(outSlots[slotCount - 1].iBuf[0]));
        }
        break;
    case 0x7BBF3625: case 0x66385B6C: // REMOVE_BLIP
        if (argIdx > 0 && rawArgs[0] > 0) {
            clr->UntrackResourceEntity(3, rawArgs[0]);
        }
        break;
    default:
        break;
    }

    // These tasks take the ped, clip name and animation dictionary first.
    switch (hash) {
    case 0x28EE78D8: case 0x52202E76: case 0x75533E74: case 0x30BA2716:
    case 0x02534709: case 0x273C2D35: case 0x34574B2A: case 0x1A122D03:
        if (lua_type(L, 3) == LUA_TSTRING && lua_type(L, 4) == LUA_TSTRING) {
            float blendIn = lua_isnumber(L, 5) ? static_cast<float>(lua_tonumber(L, 5)) : 8.0f;
            float speed = 1.0f;
            float startPhase = 0.0f;
            uint16_t animFlags = PAF_NONE;
            if (hash == 0x02534709 || hash == 0x273C2D35 || hash == 0x34574B2A) {
                animFlags |= PAF_UPPER_BODY;
            }
            if (hash == 0x28EE78D8 || hash == 0x52202E76) {
                if (lua_toboolean(L, 6) != 0 || (lua_isnumber(L, 6) && lua_tointeger(L, 6) != 0)) {
                    animFlags |= PAF_LOOP;
                }
            } else if (hash == 0x75533E74 || hash == 0x1A122D03 || hash == 0x30BA2716) {
                uint32_t rawFlags = lua_isnumber(L, 7) ? static_cast<uint32_t>(lua_tointeger(L, 7)) : 0;
                if (rawFlags & 0x20u) animFlags |= PAF_UPPER_BODY;
                if (rawFlags & 0x01u) animFlags |= PAF_LOOP;
                if (rawFlags & 0x02u) animFlags |= PAF_HOLD_LAST;
                if (hash == 0x1A122D03 && lua_isnumber(L, 8)) {
                    startPhase = static_cast<float>(lua_tonumber(L, 8));
                }
            } else if (hash == 0x34574B2A || hash == 0x02534709 || hash == 0x273C2D35) {
                if (lua_isnumber(L, 8) && lua_tointeger(L, 8) != 0) animFlags |= PAF_LOOP;
                if (lua_isnumber(L, 9) && lua_tointeger(L, 9) != 0) animFlags |= PAF_HOLD_LAST;
            }
            clr->Adapter().ObserveScriptAnimation(
                rawArgs[0], lua_tostring(L, 4), lua_tostring(L, 3),
                blendIn, speed, animFlags, startPhase);
        }
        break;
    }
    if (!lua_checkstack(L, static_cast<int>(slotCount * 3 + 4))) {
        GTAIVAdapter::Log("[Native] Lua result stack exhausted");
        return 0;
    }
    int retCount = 0;
    if (hasExplicitResult) {
        if (resultType == MarkerKind::ResultInt) {
            int32_t iv = 0;
            std::memcpy(&iv, &retBuf[0], 4);
            lua_pushinteger(L, iv);
            retCount++;
        } else if (resultType == MarkerKind::ResultFloat) {
            float fv = 0.0f;
            std::memcpy(&fv, &retBuf[0], 4);
            lua_pushnumber(L, fv);
            retCount++;
        } else if (resultType == MarkerKind::ResultString) {
            const char* sp = reinterpret_cast<const char*>(retBuf[0]);
            lua_pushstring(L, sp ? sp : "");
            retCount++;
        } else if (resultType == MarkerKind::ResultVector) {
            float* vp = reinterpret_cast<float*>(retBuf);
            lua_pushnumber(L, vp[0]);
            lua_pushnumber(L, vp[1]);
            lua_pushnumber(L, vp[2]);
            retCount += 3;
        }
    } else if (returnAnyway) {
        lua_pushboolean(L, retBuf[0] != 0 ? 1 : 0);
        retCount++;
    }

    for (size_t i=0;i<slotCount;i++) {
        const auto& slot=outSlots[i];
        if (slot.kind == MarkerKind::PtrInt) {
            lua_pushinteger(L, slot.iBuf[0]);
            retCount++;
        } else if (slot.kind == MarkerKind::PtrFloat) {
            lua_pushnumber(L, slot.fBuf[0]);
            retCount++;
        } else if (slot.kind == MarkerKind::PtrVector) {
            lua_pushnumber(L, slot.fBuf[0]);
            lua_pushnumber(L, slot.fBuf[1]);
            lua_pushnumber(L, slot.fBuf[2]);
            retCount += 3;
        }
    }
    return retCount;
}

int Lua_ScriptMenuFrame(lua_State* L) {
    auto* clr=GetCLR(L);
    if (!clr) return 0;
    const char* title=luaL_checkstring(L,1);
    luaL_checktype(L,2,LUA_TTABLE);
    std::vector<std::string> items;
    size_t n=static_cast<size_t>(std::min<lua_Unsigned>(lua_rawlen(L,2),10));
    for (size_t i=1;i<=n;i++) {
        lua_rawgeti(L,2,i);
        const char* s=lua_tostring(L,-1);
        items.emplace_back(s ? std::string(s).substr(0,160) : "");
        lua_pop(L,1);
    }
    auto [selection,wheel]=clr->Adapter().ScriptMenuFrame(title,items,
        int(luaL_optinteger(L,3,1)),int(luaL_optinteger(L,4,1)));
    lua_pushinteger(L,selection); lua_pushinteger(L,wheel); return 2;
}
int Lua_ScriptMenuClose(lua_State* L) {
    if(auto* clr=GetCLR(L)) clr->Adapter().CloseScriptMenu();
    return 0;
}

int Lua_CreateThread(lua_State* L) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_State* co = lua_newthread(L);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushvalue(L, 1);
    lua_xmove(L, co, 1);
    if (auto* clr = GetCLR(L)) clr->AddThread(co, ref);
    return 0;
}

int Lua_Wait(lua_State* L) {
    if (!lua_isyieldable(L)) {
        return 0;
    }
    lua_Integer ms = luaL_checkinteger(L, 1);
    lua_pushinteger(L, ms < 0 ? 0 : ms);
    return lua_yield(L, 1);
}

int Lua_CitizenTrace(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    if (s && *s) {
        std::string msg = s;
        while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) msg.pop_back();
        if (!msg.empty()) GTAIVAdapter::Log("[Trace] " + msg);
    }
    return 0;
}

int Lua_Print(lua_State* L) {
    int n = lua_gettop(L);
    std::string out;
    for (int i = 1; i <= n; ++i) {
        if (i > 1) out += " ";
        size_t len = 0;
        const char* s = luaL_tolstring(L, i, &len);
        out += (s ? std::string(s, len) : "nil");
        lua_pop(L, 1);
    }
    if (auto* clr = GetCLR(L)) clr->Adapter().PushConsoleLog("[Script] " + out);
    return 0;
}

int Lua_ExecuteCommand(lua_State* L) {
    const char* cmd = luaL_optstring(L, 1, "");
    if (auto* clr = GetCLR(L); clr && cmd && *cmd) {
        clr->ExecuteClientCommand(cmd);
    }
    return 0;
}

int Lua_Notify(lua_State* L) {
    const char* s = luaL_checkstring(L, 1);
    if (auto* clr = GetCLR(L)) clr->Adapter().PushNotification(s ? s : "");
    return 0;
}

int Lua_RegisterNetEvent(lua_State*) { return 0; }

int Lua_AddEventHandler(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    if (auto* clr = GetCLR(L)) clr->AddEventHandler(name, ref);
    return 0;
}

nlohmann::json ClientLuaToJson(lua_State* L, int idx, int depth = 0) {
    if (depth > 16 || !lua_checkstack(L, 4)) return nullptr;
    int absIdx = lua_absindex(L, idx);
    int t = lua_type(L, absIdx);
    if (t == LUA_TBOOLEAN) return static_cast<bool>(lua_toboolean(L, absIdx));
    if (t == LUA_TNUMBER) {
        if (lua_isinteger(L, absIdx)) return static_cast<int64_t>(lua_tointeger(L, absIdx));
        return lua_tonumber(L, absIdx);
    }
    if (t == LUA_TSTRING) return std::string(lua_tostring(L, absIdx));
    if (t == LUA_TTABLE) {
        lua_Integer len = static_cast<lua_Integer>(lua_rawlen(L, absIdx));
        bool isArray = (len > 0);
        if (isArray) {
            nlohmann::json arr = nlohmann::json::array();
            for (lua_Integer i = 1; i <= len; ++i) {
                lua_rawgeti(L, absIdx, i);
                arr.push_back(ClientLuaToJson(L, -1, depth + 1));
                lua_pop(L, 1);
            }
            return arr;
        }
        nlohmann::json obj = nlohmann::json::object();
        lua_pushnil(L);
        while (lua_next(L, absIdx) != 0) {
            std::string key;
            if (lua_type(L, -2) == LUA_TSTRING) key = lua_tostring(L, -2);
            else if (lua_isinteger(L, -2)) key = std::to_string(lua_tointeger(L, -2));
            if (!key.empty()) obj[key] = ClientLuaToJson(L, -1, depth + 1);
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
    for (int i = 2; i <= top; ++i) arr.push_back(ClientLuaToJson(L, i));
    if (auto* clr = GetCLR(L)) clr->DispatchNetEvent(name, arr.dump());
    return 0;
}

int Lua_TriggerServerEvent(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    nlohmann::json arr = nlohmann::json::array();
    int top = lua_gettop(L);
    for (int i = 2; i <= top; ++i) arr.push_back(ClientLuaToJson(L, i));
    if (auto* clr = GetCLR(L)) clr->SendToServer(name, arr.dump());
    return 0;
}

void PushJsonToClientLua(lua_State* L, const nlohmann::json& j, int depth = 0) {
    if (depth > 24 || !lua_checkstack(L, 4)) {
        GTAIVAdapter::Log("[Lua] JSON stack or nesting limit exceeded");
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
            PushJsonToClientLua(L, item, depth + 1);
            lua_rawseti(L, -2, idx++);
        }
    } else if (j.is_object()) {
        lua_newtable(L);
        for (auto it = j.begin(); it != j.end(); ++it) {
            lua_pushlstring(L, it.key().data(), it.key().size());
            PushJsonToClientLua(L, it.value(), depth + 1);
            lua_settable(L, -3);
        }
    } else {
        lua_pushnil(L);
    }
}

int Lua_SendNUIMessage(lua_State* L) {
    auto* clr = GetCLR(L);
    if (!clr) return 0;
    if (!clr->CanSendNuiMessage(clr->CurrentResource())) {
        return 0;
    }
    std::string payload = "{}";
    if (lua_type(L, 1) == LUA_TSTRING) {
        payload = lua_tostring(L, 1);
    } else if (lua_type(L, 1) == LUA_TTABLE) {
        payload = ClientLuaToJson(L, 1).dump();
    }
    clr->Nui().PostNuiMessage(clr->CurrentResource(), payload);
    return 0;
}

int Lua_RegisterCommand(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (name && *name) {
        lua_pushvalue(L, 2);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        if (auto* clr = GetCLR(L)) clr->AddCommand(name, ref);
    }
    return 0;
}

int Lua_SetNuiFocus(lua_State* L) {
    auto* clr = GetCLR(L);
    if (!clr) return 0;
    bool hf = lua_toboolean(L, 1) != 0;
    bool hc = lua_gettop(L) >= 2 ? (lua_toboolean(L, 2) != 0) : hf;
    clr->SetNuiFocusFromResource(clr->CurrentResource(), hf, hc);
    return 0;
}

int Lua_RegisterNUICallback(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_pushvalue(L, 2);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    if (auto* clr = GetCLR(L)) clr->AddNuiCallback(name ? name : "", ref);
    return 0;
}

int Lua_GetCurrentResourceName(lua_State* L) {
    auto* clr = GetCLR(L);
    lua_pushstring(L, clr ? clr->CurrentResource().c_str() : "fourm");
    return 1;
}

int Lua_GetPlayerId(lua_State* L) {
    lua_pushinteger(L, 0);
    return 1;
}

int Lua_GetPlayerFromServerId(lua_State* L) {
    auto* clr = GetCLR(L);
    int id = static_cast<int>(luaL_checkinteger(L, 1));
    if (!clr || id <= 0 || id >= INVALID_PLAYER_ID) lua_pushinteger(L, -1);
    else if (id == clr->LocalPlayerId()) lua_pushinteger(L, 0);
    else lua_pushinteger(L, clr->Adapter().IsRemotePlayerActive(static_cast<uint16_t>(id)) ? id : -1);
    return 1;
}

int Lua_GetPlayerServerId(lua_State* L) {
    auto slot = luaL_optinteger(L, 1, 0);
    if (slot > 0) { lua_pushinteger(L, slot); return 1; }
    auto* clr = GetCLR(L);
    lua_pushinteger(L, clr ? static_cast<lua_Integer>(clr->LocalPlayerId()) : 0);
    return 1;
}

int Lua_ClientGetRoutingBucket(lua_State* L) {
    auto* clr = GetCLR(L);
    lua_pushinteger(L, clr ? static_cast<lua_Integer>(clr->QueryRoutingBucket()) : 0);
    return 1;
}

int Lua_ClientSetStateBagRaw(lua_State* L) {
    const char* bag = luaL_checkstring(L, 1);
    const char* key = luaL_checkstring(L, 2);
    std::string valJson = lua_isnil(L, 3) ? "null" : ClientLuaToJson(L, 3).dump();
    bool replicated = lua_isnoneornil(L, 4) ? false : (lua_toboolean(L, 4) != 0);
    if (auto* clr = GetCLR(L)) clr->SetLocalStateBag(bag, key, valJson, replicated);
    return 0;
}

void PushJsonToClientLua(lua_State* L, const nlohmann::json& j, int depth);

int Lua_ClientGetStateBagRaw(lua_State* L) {
    const char* bag = luaL_checkstring(L, 1);
    const char* key = luaL_checkstring(L, 2);
    if (auto* clr = GetCLR(L)) {
        std::string v = clr->GetLocalStateBag(bag, key);
        if (!v.empty() && v != "null") {
            auto j = nlohmann::json::parse(v, nullptr, false);
            if (!j.is_discarded()) {
                PushJsonToClientLua(L, j, 0);
                return 1;
            }
        }
    }
    lua_pushnil(L);
    return 1;
}

int Lua_ClientAddStateBagChangeHandler(lua_State* L) {
    std::string keyFilter = lua_isnil(L, 1) ? "" : luaL_checkstring(L, 1);
    std::string bagFilter = lua_isnil(L, 2) ? "" : luaL_checkstring(L, 2);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    lua_pushvalue(L, 3);
    int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    uint32_t cookie = 0;
    if (auto* clr = GetCLR(L)) cookie = clr->AddStateBagChangeHandler(keyFilter, bagFilter, ref);
    lua_pushinteger(L, static_cast<lua_Integer>(cookie));
    return 1;
}

int Lua_ClientRemoveStateBagChangeHandler(lua_State* L) {
    uint32_t cookie = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    bool ok = false;
    if (auto* clr = GetCLR(L)) ok = clr->RemoveStateBagChangeHandler(cookie);
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int Lua_CreateDui(lua_State* L) {
    auto* clr = GetCLR(L);
    if (!clr || !clr->EnsureNuiInitialized()) { lua_pushinteger(L, 0); return 1; }
    const char* url = luaL_checkstring(L, 1);
    int w = static_cast<int>(luaL_optinteger(L, 2, 512));
    int h = static_cast<int>(luaL_optinteger(L, 3, 512));
    uint32_t id = clr->Nui().CreateDui(clr->CurrentResource(), url ? url : "", w, h);
    if (id) clr->TrackResourceDui(id);
    lua_pushinteger(L, static_cast<lua_Integer>(id));
    return 1;
}

int Lua_SetDuiUrl(lua_State* L) {
    auto* clr = GetCLR(L);
    uint32_t id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    const char* url = luaL_checkstring(L, 2);
    if (clr && id && url) clr->Nui().SetDuiUrl(id, url);
    return 0;
}

int Lua_DestroyDui(lua_State* L) {
    auto* clr = GetCLR(L);
    uint32_t id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    if (clr && id) {
        clr->UntrackResourceDui(id);
        clr->Adapter().RemoveDuiVisual(id);
        clr->Nui().DestroyDui(id);
    }
    return 0;
}

int Lua_SendDuiMessage(lua_State* L) {
    auto* clr = GetCLR(L);
    uint32_t id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    if (!clr || !id) return 0;
    std::string payload = "{}";
    if (lua_type(L, 2) == LUA_TSTRING) payload = lua_tostring(L, 2);
    else if (lua_type(L, 2) == LUA_TTABLE) payload = ClientLuaToJson(L, 2).dump();
    clr->Nui().SendDuiMessage(id, payload);
    return 0;
}

int Lua_DrawDui3D(lua_State* L) {
    auto* clr = GetCLR(L);
    uint32_t id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    if (!clr || !id) return 0;
    Vec3 pos{static_cast<float>(luaL_checknumber(L, 2)),
             static_cast<float>(luaL_checknumber(L, 3)),
             static_cast<float>(luaL_checknumber(L, 4))};
    float w = static_cast<float>(luaL_optnumber(L, 5, 1.5));
    float h = static_cast<float>(luaL_optnumber(L, 6, 0.9));
    Vec3 rot{static_cast<float>(luaL_optnumber(L, 7, 0.0)),
             static_cast<float>(luaL_optnumber(L, 8, 0.0)),
             static_cast<float>(luaL_optnumber(L, 9, 0.0))};
    float alpha = static_cast<float>(luaL_optnumber(L, 10, 1.0));
    clr->Adapter().SubmitDui3D(id, pos, w, h, rot, alpha);
    return 0;
}

int Lua_AttachDuiToVehicle(lua_State* L) {
    auto* clr = GetCLR(L);
    uint32_t id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    uint32_t car = static_cast<uint32_t>(luaL_checkinteger(L, 2));
    if (!clr || !id || !car) return 0;
    Vec3 off{static_cast<float>(luaL_optnumber(L, 3, 0.0)),
             static_cast<float>(luaL_optnumber(L, 4, 0.0)),
             static_cast<float>(luaL_optnumber(L, 5, 1.2))};
    float w = static_cast<float>(luaL_optnumber(L, 6, 1.2));
    float h = static_cast<float>(luaL_optnumber(L, 7, 0.7));
    Vec3 rot{static_cast<float>(luaL_optnumber(L, 8, 0.0)),
             static_cast<float>(luaL_optnumber(L, 9, 0.0)),
             static_cast<float>(luaL_optnumber(L, 10, 0.0))};
    float alpha = static_cast<float>(luaL_optnumber(L, 11, 1.0));
    clr->Adapter().AttachDuiToVehicle(id, car, off, w, h, rot, alpha);
    return 0;
}

int Lua_DetachDui(lua_State* L) {
    auto* clr = GetCLR(L);
    uint32_t id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    if (clr && id) clr->Adapter().DetachDui(id);
    return 0;
}

int Lua_IsDuiAvailable(lua_State* L) {
    auto* clr = GetCLR(L);
    uint32_t id = static_cast<uint32_t>(luaL_checkinteger(L, 1));
    lua_pushboolean(L, (clr && id && clr->Nui().HasDui(id)) ? 1 : 0);
    return 1;
}

int Lua_GetPlayerChar(lua_State* L) {
    auto* clr = GetCLR(L);
    if (!clr) { lua_pushinteger(L, 0); return 1; }
    auto id = luaL_optinteger(L, 1, 0);
    uint32_t ped = id > 0 && id != clr->LocalPlayerId()
        ? clr->Adapter().GetRemotePedHandle(static_cast<uint16_t>(id)) : clr->Adapter().GetLocalPedHandle();
    lua_pushinteger(L, static_cast<lua_Integer>(ped));
    return 1;
}

int Lua_GetPlayerName(lua_State* L) {
    auto* clr = GetCLR(L);
    if (!clr) { lua_pushstring(L, "Player"); return 1; }
    int pid = static_cast<int>(luaL_optinteger(L, 1, 0));
    if (pid <= 0 || pid == static_cast<int>(clr->LocalPlayerId())) {
        lua_pushstring(L, clr->LocalPlayerName().c_str());
    } else {
        std::string rname = clr->Adapter().GetRemotePlayerName(static_cast<uint16_t>(pid));
        if (rname.empty()) rname = "Player#" + std::to_string(pid);
        lua_pushstring(L, rname.c_str());
    }
    return 1;
}

int Lua_GetPlayers(lua_State* L) {
    auto* clr = GetCLR(L);
    lua_newtable(L);
    if (clr) {
        lua_pushinteger(L, 0);
        lua_rawseti(L, -2, 1);
        int index = 2;
        for (auto id : clr->Adapter().ActiveRemoteIds()) {
            if (id == clr->LocalPlayerId()) continue;
            lua_pushinteger(L, id);
            lua_rawseti(L, -2, index++);
        }
    }
    return 1;
}

int Lua_JsonEncode(lua_State* L) {
    std::string s = ClientLuaToJson(L, 1).dump();
    lua_pushlstring(L, s.data(), s.size());
    return 1;
}

int Lua_JsonDecode(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "null");
    try {
        auto j = nlohmann::json::parse(s ? s : "null");
        PushJsonToClientLua(L, j);
    } catch (...) {
        lua_pushnil(L);
    }
    return 1;
}

int Lua_RemoveEventHandler(lua_State*) { return 0; }
int Lua_RegisterNuiCallbackType(lua_State*) { return 0; }

int Lua_GetHashKey(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    uint32_t hash = 0;
    if (s) {
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
            unsigned char c = (*p >= 'A' && *p <= 'Z') ? static_cast<unsigned char>(*p + 32) : *p;
            hash += c;
            hash += (hash << 10);
            hash ^= (hash >> 6);
        }
        hash += (hash << 3);
        hash ^= (hash >> 11);
        hash += (hash << 15);
    }
    lua_pushinteger(L, static_cast<lua_Integer>(static_cast<int32_t>(hash)));
    return 1;
}

int Lua_GetGameTimer(lua_State* L) {
    lua_pushinteger(L, static_cast<lua_Integer>(GetTickCount64() & 0x7FFFFFFF));
    return 1;
}

static void RestoreFourMGlobals(lua_State* L) {
    // natives_iv.lua overwrites Wait/GetPlayerId/GetPlayerName/etc. with raw RAGE native stubs.
    // Re-register FourM's Lua coroutine & multiplayer implementations immediately after loading natives.
    lua_register(L, "FourMMenuFrame", Lua_ScriptMenuFrame);
    lua_register(L, "FourMMenuClose", Lua_ScriptMenuClose);
    lua_register(L, "CreateThread", Lua_CreateThread);
    lua_register(L, "Wait", Lua_Wait);
    lua_register(L, "print", Lua_Print);
    lua_register(L, "Print", Lua_Print);
    lua_register(L, "Notify", Lua_Notify);
    lua_register(L, "RegisterNetEvent", Lua_RegisterNetEvent);
    lua_register(L, "RegisterServerEvent", Lua_RegisterNetEvent);
    lua_register(L, "AddEventHandler", Lua_AddEventHandler);
    lua_register(L, "RemoveEventHandler", Lua_RemoveEventHandler);
    lua_register(L, "TriggerEvent", Lua_TriggerEvent);
    lua_register(L, "TriggerServerEvent", Lua_TriggerServerEvent);
    lua_register(L, "SendNUIMessage", Lua_SendNUIMessage);
    lua_register(L, "SendNuiMessage", Lua_SendNUIMessage);
    lua_register(L, "SetNuiFocus", Lua_SetNuiFocus);
    lua_register(L, "RegisterNUICallback", Lua_RegisterNUICallback);
    lua_register(L, "RegisterNuiCallbackType", Lua_RegisterNuiCallbackType);
    lua_register(L, "RegisterCommand", Lua_RegisterCommand);
    lua_register(L, "ExecuteCommand", Lua_ExecuteCommand);
    lua_register(L, "GetCurrentResourceName", Lua_GetCurrentResourceName);
    lua_register(L, "GetPlayerId", Lua_GetPlayerId);
    lua_register(L, "GetPlayerChar", Lua_GetPlayerChar);
    lua_register(L, "GetPlayerName", Lua_GetPlayerName);
    lua_register(L, "GetPlayers", Lua_GetPlayers);
    lua_register(L, "GetPlayerFromServerId", Lua_GetPlayerFromServerId);
    lua_register(L, "GetPlayerServerId", Lua_GetPlayerServerId);
    lua_register(L, "GetHashKey", Lua_GetHashKey);
    lua_register(L, "GetGameTimer", Lua_GetGameTimer);
    lua_register(L, "GetPlayerRoutingBucket", Lua_ClientGetRoutingBucket);
    lua_register(L, "__fourmSetStateBag", Lua_ClientSetStateBagRaw);
    lua_register(L, "__fourmGetStateBag", Lua_ClientGetStateBagRaw);
    lua_register(L, "AddStateBagChangeHandler", Lua_ClientAddStateBagChangeHandler);
    lua_register(L, "RemoveStateBagChangeHandler", Lua_ClientRemoveStateBagChangeHandler);
    lua_register(L, "CreateDui", Lua_CreateDui);
    lua_register(L, "SetDuiUrl", Lua_SetDuiUrl);
    lua_register(L, "DestroyDui", Lua_DestroyDui);
    lua_register(L, "SendDuiMessage", Lua_SendDuiMessage);
    lua_register(L, "DrawDui3D", Lua_DrawDui3D);
    lua_register(L, "AttachDuiToVehicle", Lua_AttachDuiToVehicle);
    lua_register(L, "DetachDui", Lua_DetachDui);
    lua_register(L, "IsDuiAvailable", Lua_IsDuiAvailable);
}

} // namespace

ClientLuaRuntime::ClientLuaRuntime(GTAIVAdapter& adapter) : adapter_(adapter) {}

ClientLuaRuntime::~ClientLuaRuntime() {
    Shutdown();
    nui_.Shutdown();
    nuiInitialized_ = false;
}

bool ClientLuaRuntime::Init(const std::string& nativesLuaPath) {
    Shutdown();
    L_ = luaL_newstate();
    if (!L_) return false;
    luaL_openlibs(L_);
    lua_gc(L_, LUA_GCINC, 140, 100, 12);

    luaL_newmetatable(L_, "FourM.NativeMarker");
    lua_pop(L_, 1);

    lua_pushlightuserdata(L_, this);
    lua_setfield(L_, LUA_REGISTRYINDEX, "__fourm_clr");

    // Citizen table (compatible with CitizenIV / FiveM native wrappers)
    lua_newtable(L_);
    lua_pushcfunction(L_, Lua_PtrInt); lua_setfield(L_, -2, "PointerValueInt");
    lua_pushcfunction(L_, Lua_PtrFloat); lua_setfield(L_, -2, "PointerValueFloat");
    lua_pushcfunction(L_, Lua_PtrVec); lua_setfield(L_, -2, "PointerValueVector");
    lua_pushcfunction(L_, Lua_PtrIntInit); lua_setfield(L_, -2, "PointerValueIntInitialized");
    lua_pushcfunction(L_, Lua_PtrFloatInit); lua_setfield(L_, -2, "PointerValueFloatInitialized");
    lua_pushcfunction(L_, Lua_RetAnyway); lua_setfield(L_, -2, "ReturnResultAnyway");
    lua_pushcfunction(L_, Lua_ResInt); lua_setfield(L_, -2, "ResultAsInteger");
    lua_pushcfunction(L_, Lua_ResFloat); lua_setfield(L_, -2, "ResultAsFloat");
    lua_pushcfunction(L_, Lua_ResString); lua_setfield(L_, -2, "ResultAsString");
    lua_pushcfunction(L_, Lua_ResVec); lua_setfield(L_, -2, "ResultAsVector");
    lua_pushcfunction(L_, Lua_InvokeNative); lua_setfield(L_, -2, "InvokeNative");
    lua_pushcfunction(L_, Lua_CreateThread); lua_setfield(L_, -2, "CreateThread");
    lua_pushcfunction(L_, Lua_Wait); lua_setfield(L_, -2, "Wait");
    lua_pushcfunction(L_, Lua_CitizenTrace); lua_setfield(L_, -2, "Trace");
    lua_setglobal(L_, "Citizen");

    lua_register(L_, "FourMMenuFrame", Lua_ScriptMenuFrame);
    lua_register(L_, "FourMMenuClose", Lua_ScriptMenuClose);
    lua_register(L_, "CreateThread", Lua_CreateThread);
    lua_register(L_, "Wait", Lua_Wait);
    lua_register(L_, "print", Lua_Print);
    lua_register(L_, "Print", Lua_Print);
    lua_register(L_, "Notify", Lua_Notify);
    lua_register(L_, "RegisterNetEvent", Lua_RegisterNetEvent);
    lua_register(L_, "RegisterServerEvent", Lua_RegisterNetEvent);
    lua_register(L_, "AddEventHandler", Lua_AddEventHandler);
    lua_register(L_, "RemoveEventHandler", Lua_RemoveEventHandler);
    lua_register(L_, "TriggerEvent", Lua_TriggerEvent);
    lua_register(L_, "TriggerServerEvent", Lua_TriggerServerEvent);
    lua_register(L_, "SendNUIMessage", Lua_SendNUIMessage);
    lua_register(L_, "SendNuiMessage", Lua_SendNUIMessage);
    lua_register(L_, "SetNuiFocus", Lua_SetNuiFocus);
    lua_register(L_, "RegisterNUICallback", Lua_RegisterNUICallback);
    lua_register(L_, "RegisterNuiCallbackType", Lua_RegisterNuiCallbackType);
    lua_register(L_, "RegisterCommand", Lua_RegisterCommand);
    lua_register(L_, "ExecuteCommand", Lua_ExecuteCommand);
    lua_register(L_, "GetCurrentResourceName", Lua_GetCurrentResourceName);
    lua_register(L_, "GetPlayerId", Lua_GetPlayerId);
    lua_register(L_, "GetPlayerChar", Lua_GetPlayerChar);
    lua_register(L_, "GetPlayerName", Lua_GetPlayerName);
    lua_register(L_, "GetPlayers", Lua_GetPlayers);
    lua_register(L_, "GetPlayerFromServerId", Lua_GetPlayerFromServerId);
    lua_register(L_, "GetPlayerServerId", Lua_GetPlayerServerId);
    lua_register(L_, "GetHashKey", Lua_GetHashKey);
    lua_register(L_, "GetGameTimer", Lua_GetGameTimer);
    lua_register(L_, "GetPlayerRoutingBucket", Lua_ClientGetRoutingBucket);
    lua_register(L_, "__fourmSetStateBag", Lua_ClientSetStateBagRaw);
    lua_register(L_, "__fourmGetStateBag", Lua_ClientGetStateBagRaw);
    lua_register(L_, "AddStateBagChangeHandler", Lua_ClientAddStateBagChangeHandler);
    lua_register(L_, "RemoveStateBagChangeHandler", Lua_ClientRemoveStateBagChangeHandler);
    lua_register(L_, "CreateDui", Lua_CreateDui);
    lua_register(L_, "SetDuiUrl", Lua_SetDuiUrl);
    lua_register(L_, "DestroyDui", Lua_DestroyDui);
    lua_register(L_, "SendDuiMessage", Lua_SendDuiMessage);
    lua_register(L_, "DrawDui3D", Lua_DrawDui3D);
    lua_register(L_, "AttachDuiToVehicle", Lua_AttachDuiToVehicle);
    lua_register(L_, "DetachDui", Lua_DetachDui);
    lua_register(L_, "IsDuiAvailable", Lua_IsDuiAvailable);

    // json global table
    lua_newtable(L_);
    lua_pushcfunction(L_, Lua_JsonEncode); lua_setfield(L_, -2, "encode");
    lua_pushcfunction(L_, Lua_JsonDecode); lua_setfield(L_, -2, "decode");
    lua_setglobal(L_, "json");

    // exports global table with per-resource env + _G fallback & self-stripping
    RunString(R"LUA(
        __fourm_res_envs = {}
        exports = setmetatable({}, {
            __index = function(t, k)
                local sub = rawget(t, k)
                if not sub then
                    sub = setmetatable({}, {
                        __index = function(s, fnName)
                            local renv = __fourm_res_envs[k]
                            local f = rawget(s, fnName) or (renv and rawget(renv, fnName)) or _G[fnName]
                            if type(f) == "function" then
                                return function(first, ...)
                                    if first == s then return f(...) end
                                    return f(first, ...)
                                end
                            end
                            return function() end
                        end
                    })
                    rawset(t, k, sub)
                end
                return sub
            end,
            __call = function(t, name, fn)
                local r = GetCurrentResourceName()
                if not rawget(t, r) then local _ = t[r] end
                t[r][name] = fn
            end
        })
        local function __MakeClientStateBag(bagName, isGlobal)
            local bag = {}
            function bag:set(key, value, replicated)
                if isGlobal then return end
                if replicated == nil then replicated = false end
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
                    if isGlobal then return end
                    __fourmSetStateBag(bagName, tostring(k), v, true)
                end
            })
        end
        GlobalState = __MakeClientStateBag("global", true)
        function Player(id)
            local num = tonumber(id) or 0
            local sid = (num <= 0 or num == GetPlayerId()) and GetPlayerServerId(GetPlayerId()) or num
            return { state = __MakeClientStateBag("player:" .. tostring(sid), false) }
        end
        function Entity(entOrNetId)
            return { state = __MakeClientStateBag("entity:" .. tostring(tonumber(entOrNetId) or 0), false) }
        end
        LocalPlayer = setmetatable({}, {
            __index = function(_, k)
                if k == "state" then
                    return Player(GetPlayerServerId(GetPlayerId())).state
                end
            end
        })
    )LUA", "fourm_exports_init");

    std::string resolvedNatives = nativesLuaPath;
    if (resolvedNatives.empty() || !fs::exists(resolvedNatives)) {
        HMODULE selfMod = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(&Lua_GetHashKey), &selfMod) && selfMod) {
            char dllPath[MAX_PATH] = {};
            GetModuleFileNameA(selfMod, dllPath, MAX_PATH);
            fs::path candidate = fs::path(dllPath).parent_path() / "natives_iv.lua";
            if (fs::exists(candidate)) resolvedNatives = candidate.string();
        }
    }
    if (!resolvedNatives.empty() && fs::exists(resolvedNatives)) {
        RunFile(resolvedNatives);
        RestoreFourMGlobals(L_);
        GTAIVAdapter::Log("[Lua] Loaded natives file (FourM globals restored): " + resolvedNatives);
    }
    return true;
}

void ClientLuaRuntime::Shutdown() {
    adapter_.hasHtmlChat = false;
    adapter_.SetNuiMouseActive(false);
    adapter_.ClearDuiVisuals();
    if (nuiInitialized_) {
        nui_.ClearDuis();
        nui_.SetFocus(false, false, "");
        nui_.ClearResourcePages();
    }
    stateBagHandlers_.clear();
    localStateBags_.clear();
    resourcesLoaded_ = false;
    focusedResource_.clear();
    focusedHasKeyboard_ = focusedHasCursor_ = false;
    frameSensitive_ = false;
    threads_.clear();
    nextThreadWake_=profileSince_=0; luaCosts_.clear();
    pendingThreads_.clear();
    { std::lock_guard lock(nuiCbMutex_); pendingNuiCbs_.clear(); }
    eventHandlers_.clear();
    nuiCallbacks_.clear();
    commands_.clear();
    resHandles_.clear();
    duiOwners_.clear();
    if (L_) {
        lua_close(L_);
        L_ = nullptr;
    }
}

bool ClientLuaRuntime::RunFile(const std::string& path) {
    if (!L_) return false;
    if (luaL_dofile(L_, path.c_str()) != LUA_OK) {
        const char* err = lua_tostring(L_, -1);
        GTAIVAdapter::Log(std::string("[LuaErr] ") + (err ? err : "Unknown error"));
        adapter_.PushConsoleLog(std::string("[LuaErr] ") + (err ? err : "Unknown error"));
        lua_pop(L_, 1);
        return false;
    }
    return true;
}

bool ClientLuaRuntime::RunString(const std::string& code, const std::string& chunkName) {
    if (!L_) return false;
    if (luaL_loadbuffer(L_, code.data(), code.size(), chunkName.c_str()) != LUA_OK ||
        lua_pcall(L_, 0, 0, 0) != LUA_OK) {
        const char* err = lua_tostring(L_, -1);
        adapter_.PushConsoleLog(std::string("[LuaErr] ") + (err ? err : "Unknown error"));
        lua_pop(L_, 1);
        return false;
    }
    return true;
}

static std::string ClientThreadSource(lua_State* co,const std::string& owner) {
    lua_Debug info{};
    if(lua_gettop(co)>0 && lua_checkstack(co,1)) {
        lua_pushvalue(co,-1);
        if(lua_getinfo(co,">S",&info) && info.source)
            return owner+" "+std::string(info.source,info.srclen);
    }
    return owner;
}

void ClientLuaRuntime::AddThread(lua_State* co, int ref) {
    nextThreadWake_=0;
    if (insideTick_) {
        pendingThreads_.push_back({ref, co, 0, currentResource_,ClientThreadSource(co,currentResource_)});
    } else {
        threads_.push_back({ref, co, 0, currentResource_,ClientThreadSource(co,currentResource_)});
    }
}

void ClientLuaRuntime::SetNuiFocusFromResource(const std::string& resName, bool hasFocus, bool hasCursor) {
    if (hasFocus || hasCursor) {
        if (!focusedResource_.empty() && focusedResource_ != resName) {
            return;
        }
        if (focusedResource_ == resName && focusedHasKeyboard_ == hasFocus && focusedHasCursor_ == hasCursor) return;
        bool cursorChanged = focusedHasCursor_ != hasCursor;
        focusedResource_ = resName;
        focusedHasKeyboard_ = hasFocus;
        focusedHasCursor_ = hasCursor;
        if (cursorChanged) adapter_.SetNuiMouseActive(hasCursor);
        nui_.SetFocus(hasFocus, hasCursor, resName);
    } else {
        if (focusedResource_.empty() || focusedResource_ != resName) return;
        focusedResource_.clear();
        focusedHasKeyboard_ = false;
        focusedHasCursor_ = false;
        adapter_.SetNuiMouseActive(false);
        nui_.SetFocus(false, false, "");
    }
}

bool ClientLuaRuntime::IsHudResource(const std::string& resName) const {
    return resName == "hud" || resName == "cosmo_hud" || resName == "fh4speed" ||
           resName == "chat" || resName == "notify" || resName == "channelfeed" ||
           resName == "screentext" || resName == "nyam_crosshair" ||
           resName == "-ExM-Release-NUI-Announce-system";
}

bool ClientLuaRuntime::CanSendNuiMessage(const std::string& resName) const {
    return !resName.empty();
}

void ClientLuaRuntime::AddCommand(const std::string& cmdName, int ref) {
    std::string lower = cmdName;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    auto prev = commands_.find(lower);
    if (prev != commands_.end() && L_) luaL_unref(L_, LUA_REGISTRYINDEX, prev->second.ref);
    commands_[lower] = {ref, currentResource_};
}

bool ClientLuaRuntime::ExecuteClientCommand(const std::string& cmdLine) {
    if (!L_ || cmdLine.empty()) return false;
    std::string raw = (cmdLine[0] == '/') ? cmdLine.substr(1) : cmdLine;
    std::istringstream iss(raw);
    std::string cmd;
    iss >> cmd;
    if (cmd.empty()) return false;
    std::string lower = cmd;
    for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower == "netgraph" || lower == "resmon") {
        adapter_.ToggleNetgraph();
        return true;
    }
    auto it = commands_.find(lower);
    if (it == commands_.end()) return false;

    std::vector<std::string> args;
    std::string a;
    while (iss >> a) args.push_back(a);

    lua_rawgeti(L_, LUA_REGISTRYINDEX, it->second.ref);
    lua_pushinteger(L_, static_cast<lua_Integer>(localPlayerId_));
    lua_newtable(L_);
    for (size_t i = 0; i < args.size(); ++i) {
        lua_pushlstring(L_, args[i].data(), args[i].size());
        lua_rawseti(L_, -2, static_cast<lua_Integer>(i + 1));
    }
    lua_pushlstring(L_, raw.data(), raw.size());
    std::string prevRes = currentResource_;
    SetCurrentResource(it->second.owner);
    int cmdStatus = lua_pcall(L_, 3, 0, 0);
    SetCurrentResource(prevRes);
    if (cmdStatus != LUA_OK) {
        const char* err = lua_tostring(L_, -1);
        GTAIVAdapter::Log(std::string("[CmdErr] ") + (err ? err : "error"));
        lua_pop(L_, 1);
    }
    return true;
}

void ClientLuaRuntime::AddEventHandler(const std::string& name, int ref) {
    eventHandlers_[name].push_back({ref, currentResource_});
}

void ClientLuaRuntime::QueueNuiCallback(const std::string& resource, const std::string& name, const std::string& body, uint32_t request) {
    std::lock_guard lock(nuiCbMutex_);
    pendingNuiCbs_.push_back({resource, name, body, request});
}

void ClientLuaRuntime::AddNuiCallback(const std::string& cbName, int ref) {
    std::string key = currentResource_ + "/" + cbName;
    auto previous = nuiCallbacks_.find(key);
    if (previous != nuiCallbacks_.end() && L_) luaL_unref(L_, LUA_REGISTRYINDEX, previous->second.ref);
    nuiCallbacks_[key] = {ref, currentResource_};
}

void ClientLuaRuntime::SendToServer(const std::string& name, const std::string& jsonArgs) {
    if (sendServerEvent_) sendServerEvent_(name, jsonArgs);
}

void ClientLuaRuntime::SetCurrentResource(const std::string& res) {
    currentResource_ = res;
    GTAIVAdapter::SetCurrentLuaResource(res.c_str());
}

void ClientLuaRuntime::SetLocalPlayerInfo(uint16_t id, const std::string& name) {
    localPlayerId_ = id;
    localPlayerName_ = name;
}

void ClientLuaRuntime::SyncNuiBounds() {
    if (nuiInitialized_) {
        nui_.SyncBounds(!adapter_.IsPreloadStandby() && adapter_.IsNativeMenuOpen());
    }
}

bool ClientLuaRuntime::EnsureNuiInitialized() {
    if (nuiInitialized_) return true;
    HWND hwnd = static_cast<HWND>(adapter_.GetGameWindowHandle());
    if (!hwnd) return false;
    nuiInitialized_ = nui_.Init(
        hwnd,
        [this](const std::string& resName, const std::string& cbName, const std::string& bodyJson, uint32_t request) {
            QueueNuiCallback(resName, cbName, bodyJson, request);
        },
        [this](const std::string& resName) {
            if (resName == "__fourm_launcher") {
                adapter_.SetLauncherFrameLoaded(true);
            }
        });
    if (nuiInitialized_) {
        adapter_.SetDuiFrameFetcher([this](uint32_t duiId, uint64_t& rev, int& w, int& h, std::vector<uint32_t>& argb) {
            return nui_.CopyDuiFrameIfNewer(duiId, rev, w, h, argb);
        });
    }
    return nuiInitialized_;
}

void ClientLuaRuntime::ShowLauncherUi(const std::string& url) {
    if (!EnsureNuiInitialized() || url.empty()) return;
    adapter_.SetLauncherFrameLoaded(false);
    nui_.LoadResourcePage("__fourm_launcher", url);
    nui_.SetFocus(true, true, "__fourm_launcher");
    adapter_.SetNuiMouseActive(true);
    GTAIVAdapter::Log("[NUI] Loaded in-game Launcher UI: " + url);
}

void ClientLuaRuntime::HideLauncherUi() {
    if (!nuiInitialized_) return;
    adapter_.SetLauncherFrameLoaded(false);
    nui_.RemoveResourcePage("__fourm_launcher");
    nui_.SetFocus(false, false, "");
    adapter_.SetNuiMouseActive(false);
}

void ClientLuaRuntime::TrackResourceEntity(uint8_t kind, uint32_t handle) {
    if (!handle || currentResource_.empty()) return;
    resHandles_[currentResource_].push_back({kind, handle});
}

void ClientLuaRuntime::UntrackResourceEntity(uint8_t kind, uint32_t handle) {
    if (!handle) return;
    for (auto& [res, list] : resHandles_) {
        auto it = std::remove_if(list.begin(), list.end(), [&](const OwnedHandle& h) {
            return h.kind == kind && h.handle == handle;
        });
        if (it != list.end()) {
            list.erase(it, list.end());
            break;
        }
    }
}

void ClientLuaRuntime::TrackResourceDui(uint32_t duiId) {
    if (duiId && !currentResource_.empty()) duiOwners_[duiId] = currentResource_;
}

void ClientLuaRuntime::UntrackResourceDui(uint32_t duiId) {
    duiOwners_.erase(duiId);
}

bool ClientLuaRuntime::ExecuteSingleResource(const std::string& resObjJson, const std::string& cacheDir,
                                             int& scriptsRun, int& uiLoaded) {
    if (!L_ || cacheDir.empty()) return false;
    nlohmann::json resObj = nlohmann::json::parse(resObjJson, nullptr, false);
    if (resObj.is_discarded() || !resObj.is_object()) return false;
    std::string resName = resObj.value("name", "");
    if (resName.empty() || !resObj.contains("files")) return false;
    fs::path cacheRoot(cacheDir);

    auto runInResEnv = [&](const std::string& filePath, int envRef) -> bool {
        if (luaL_loadfile(L_, filePath.c_str()) != LUA_OK) {
            const char* err = lua_tostring(L_, -1);
            GTAIVAdapter::Log(std::string("[LuaErr] ") + (err ? err : "load error"));
            lua_pop(L_, 1);
            return false;
        }
        lua_rawgeti(L_, LUA_REGISTRYINDEX, envRef);
        lua_setupvalue(L_, -2, 1); // Set _ENV for this chunk
        if (lua_pcall(L_, 0, 0, 0) != LUA_OK) {
            const char* err = lua_tostring(L_, -1);
            GTAIVAdapter::Log(std::string("[LuaErr] ") + (err ? err : "runtime error"));
            adapter_.PushChatMessage("LuaErr", err ? err : "Unknown error");
            lua_pop(L_, 1);
            return false;
        }
        return true;
    };

    auto runBufferInResEnv = [&](const std::string& code, const std::string& chunkName, int envRef) -> bool {
        if (luaL_loadbuffer(L_, code.data(), code.size(), chunkName.c_str()) != LUA_OK) {
            const char* err = lua_tostring(L_, -1);
            GTAIVAdapter::Log(std::string("[LuaErr] ") + (err ? err : "load error"));
            lua_pop(L_, 1);
            return false;
        }
        lua_rawgeti(L_, LUA_REGISTRYINDEX, envRef);
        lua_setupvalue(L_, -2, 1); // Set _ENV for this chunk
        if (lua_pcall(L_, 0, 0, 0) != LUA_OK) {
            const char* err = lua_tostring(L_, -1);
            GTAIVAdapter::Log(std::string("[LuaErr] ") + (err ? err : "runtime error"));
            adapter_.PushChatMessage("LuaErr", err ? err : "Unknown error");
            lua_pop(L_, 1);
            return false;
        }
        return true;
    };

    // Prefer encrypted FPK1 bundle in memory (cache/packs/<res>.fpack) so zero plaintext scripts sit on disk.
    std::unordered_map<std::string, std::string> packFiles;
    {
        fs::path packPath = cacheRoot / "packs" / (resName + ".fpack");
        std::error_code pec;
        if (fs::is_regular_file(packPath, pec)) {
            std::vector<fourm::pack::PackInputEntry> pEntries;
            if (fourm::pack::ReadEncryptedPack(packPath, resName, pEntries)) {
                for (auto& pe : pEntries) {
                    std::string norm = pe.relPath;
                    std::replace(norm.begin(), norm.end(), '\\', '/');
                    packFiles[std::move(norm)] = std::move(pe.data);
                }
            }
        }
    }

    SetCurrentResource(resName);

    // Create isolated per-resource _ENV inheriting _G
    lua_newtable(L_);
    lua_newtable(L_);
    lua_getglobal(L_, "_G");
    lua_setfield(L_, -2, "__index");
    lua_setmetatable(L_, -2);

    lua_pushstring(L_, resName.c_str());
    lua_pushcclosure(L_, [](lua_State* Ls) -> int {
        lua_pushvalue(Ls, lua_upvalueindex(1));
        return 1;
    }, 1);
    lua_setfield(L_, -2, "GetCurrentResourceName");

    lua_pushstring(L_, resName.c_str());
    lua_pushcclosure(L_, [](lua_State* Ls) -> int {
        auto* c = GetCLR(Ls);
        const char* rn = lua_tostring(Ls, lua_upvalueindex(1));
        if (!c) return 0;
        std::string rnStr = rn ? rn : "fourm";
        if (!c->CanSendNuiMessage(rnStr)) return 0;
        std::string payload = "{}";
        if (lua_type(Ls, 1) == LUA_TSTRING) payload = lua_tostring(Ls, 1);
        else if (lua_type(Ls, 1) == LUA_TTABLE) payload = ClientLuaToJson(Ls, 1).dump();
        c->Nui().PostNuiMessage(rnStr, payload);
        return 0;
    }, 1);
    lua_pushvalue(L_, -1);
    lua_setfield(L_, -3, "SendNUIMessage");
    lua_setfield(L_, -2, "SendNuiMessage");

    lua_pushstring(L_, resName.c_str());
    lua_pushcclosure(L_, [](lua_State* Ls) -> int {
        auto* c = GetCLR(Ls);
        const char* rn = lua_tostring(Ls, lua_upvalueindex(1));
        if (!c) return 0;
        bool hf = lua_toboolean(Ls, 1) != 0;
        bool hc = lua_gettop(Ls) >= 2 ? (lua_toboolean(Ls, 2) != 0) : hf;
        c->SetNuiFocusFromResource(rn ? rn : "fourm", hf, hc);
        return 0;
    }, 1);
    lua_setfield(L_, -2, "SetNuiFocus");

    lua_getglobal(L_, "__fourm_res_envs");
    lua_pushvalue(L_, -2);
    lua_setfield(L_, -2, resName.c_str());
    lua_pop(L_, 1);

    int envRef = luaL_ref(L_, LUA_REGISTRYINDEX);

    // 1) shared_script first
    for (const auto& fObj : resObj["files"]) {
        if (fObj.value("kind", "") != "shared_script") continue;
        std::string rel = fObj.value("path", "");
        if (rel.empty()) continue;
        std::string normRel = rel;
        std::replace(normRel.begin(), normRel.end(), '\\', '/');
        auto pit = packFiles.find(normRel);
        if (pit != packFiles.end()) {
            if (runBufferInResEnv(pit->second, "@" + resName + "/" + normRel, envRef)) scriptsRun++;
        } else {
            fs::path fp = cacheRoot / resName / rel;
            if (fs::exists(fp) && runInResEnv(fp.string(), envRef)) scriptsRun++;
        }
    }
    // 2) client_script next (skip legacy CitizenIV GFWL sessionmanager client scripts; FourM owns UDP sessions)
    if (resName == "sessionmanager") {
        GTAIVAdapter::Log("[Lua] Skipping legacy GFWL client scripts for 'sessionmanager' (handled natively by FourM)");
        luaL_unref(L_, LUA_REGISTRYINDEX, envRef);
        return true;
    }
    for (const auto& fObj : resObj["files"]) {
        if (fObj.value("kind", "") != "client_script") continue;
        std::string rel = fObj.value("path", "");
        if (rel.empty() || rel == "natives.lua" || rel == "natives_iv.lua") continue;
        std::string normRel = rel;
        std::replace(normRel.begin(), normRel.end(), '\\', '/');
        auto pit = packFiles.find(normRel);
        if (pit != packFiles.end()) {
            if (runBufferInResEnv(pit->second, "@" + resName + "/" + normRel, envRef)) scriptsRun++;
        } else {
            fs::path fp = cacheRoot / resName / rel;
            if (fs::exists(fp) && runInResEnv(fp.string(), envRef)) scriptsRun++;
        }
    }
    // 3) ui_page
    for (const auto& fObj : resObj["files"]) {
        if (fObj.value("kind", "") != "ui_page" || !nuiInitialized_) continue;
        std::string rel = fObj.value("path", "");
        if (rel.empty()) continue;
        std::string normRel = rel;
        std::replace(normRel.begin(), normRel.end(), '\\', '/');
        bool exists = (packFiles.find(normRel) != packFiles.end()) || fs::exists(cacheRoot / resName / rel);
        if (exists) {
            if (resName == "chat") adapter_.hasHtmlChat = true;
            nui_.LoadResourcePage(resName, rel);
            uiLoaded++;
            GTAIVAdapter::Log("[NUI] Loaded ui_page for '" + resName + "': " + rel);
        }
    }

    nlohmann::json startArgs = nlohmann::json::array({resName});
    DispatchNetEvent("onClientResourceStart", startArgs.dump());
    luaL_unref(L_, LUA_REGISTRYINDEX, envRef);
    return true;
}

bool ClientLuaRuntime::StopClientResource(const std::string& resName) {
    if (!L_ || resName.empty()) return false;
    GTAIVAdapter::Log("[HotReload] Stopping client resource '" + resName + "'");
    nlohmann::json stopArgs = nlohmann::json::array({resName});
    DispatchNetEvent("onClientResourceStop", stopArgs.dump());

    // 1) Release focus if held by this resource
    if (focusedResource_ == resName) {
        SetNuiFocusFromResource(resName, false, false);
    }
    // 2) Tear down UI page & DUIs owned by this resource
    if (nuiInitialized_) {
        nui_.RemoveResourcePage(resName);
        if (resName == "chat") adapter_.hasHtmlChat = false;
        for (auto it = duiOwners_.begin(); it != duiOwners_.end();) {
            if (it->second == resName) {
                adapter_.RemoveDuiVisual(it->first);
                nui_.DestroyDui(it->first);
                it = duiOwners_.erase(it);
            } else {
                ++it;
            }
        }
    }
    // 3) Remove threads belonging to this resource
    auto clearThreads = [&](std::vector<ClientLuaThread>& vec) {
        for (auto it = vec.begin(); it != vec.end();) {
            if (it->ownerResource == resName) {
                luaL_unref(L_, LUA_REGISTRYINDEX, it->ref);
                it = vec.erase(it);
            } else {
                ++it;
            }
        }
    };
    clearThreads(threads_);
    clearThreads(pendingThreads_);
    nextThreadWake_ = 0;

    // 4) Remove event handlers, commands, NUI callbacks, state bag handlers
    for (auto eit = eventHandlers_.begin(); eit != eventHandlers_.end();) {
        auto& list = eit->second;
        for (auto lit = list.begin(); lit != list.end();) {
            if (lit->owner == resName) {
                luaL_unref(L_, LUA_REGISTRYINDEX, lit->ref);
                lit = list.erase(lit);
            } else {
                ++lit;
            }
        }
        if (list.empty()) eit = eventHandlers_.erase(eit);
        else ++eit;
    }
    for (auto it = nuiCallbacks_.begin(); it != nuiCallbacks_.end();) {
        if (it->second.owner == resName) {
            luaL_unref(L_, LUA_REGISTRYINDEX, it->second.ref);
            it = nuiCallbacks_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = commands_.begin(); it != commands_.end();) {
        if (it->second.owner == resName) {
            luaL_unref(L_, LUA_REGISTRYINDEX, it->second.ref);
            it = commands_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = stateBagHandlers_.begin(); it != stateBagHandlers_.end();) {
        if (it->owner == resName) {
            luaL_unref(L_, LUA_REGISTRYINDEX, it->ref);
            it = stateBagHandlers_.erase(it);
        } else {
            ++it;
        }
    }
    // 5) Clear resource _ENV
    lua_getglobal(L_, "__fourm_res_envs");
    if (lua_istable(L_, -1)) {
        lua_pushnil(L_);
        lua_setfield(L_, -2, resName.c_str());
    }
    lua_pop(L_, 1);

    // 6) Delete native cars, peds, objects, blips spawned by this resource
    auto hit = resHandles_.find(resName);
    if (hit != resHandles_.end()) {
        for (auto rit = hit->second.rbegin(); rit != hit->second.rend(); ++rit) {
            adapter_.DeleteScriptEntity(rit->kind, rit->handle);
        }
        resHandles_.erase(hit);
    }
    return true;
}

bool ClientLuaRuntime::ReloadClientResource(const std::string& cacheDir, const std::string& resName,
                                            const std::string& singleManifestJson) {
    if (!L_ || resName.empty() || cacheDir.empty()) return false;
    StopClientResource(resName);
    GTAIVAdapter::RegisterStreamedAssets(cacheDir);
    if (!nuiInitialized_) EnsureNuiInitialized();
    int scriptsRun = 0;
    int uiLoaded = 0;
    bool ok = ExecuteSingleResource(singleManifestJson, cacheDir, scriptsRun, uiLoaded);
    SetCurrentResource("fourm");
    GTAIVAdapter::Log("[HotReload] Reloaded '" + resName + "' ok=" + (ok ? "1" : "0") +
                      " scripts=" + std::to_string(scriptsRun) + " ui=" + std::to_string(uiLoaded));
    return ok;
}

bool ClientLuaRuntime::LoadDownloadedResources(const std::string& cacheDir) {
    if (!L_ || resourcesLoaded_ || cacheDir.empty()) return false;
    fs::path cacheRoot(cacheDir);
    fs::path manifestPath = cacheRoot / "resources_manifest.json";
    if (!fs::exists(manifestPath)) {
        GTAIVAdapter::Log("[Lua] No resources_manifest.json in " + cacheDir);
        return false;
    }

    nui_.SetCacheDir(cacheDir);
    GTAIVAdapter::RegisterStreamedAssets(cacheDir);
    if (!nuiInitialized_) {
        EnsureNuiInitialized();
    }

    std::ifstream mf(manifestPath);
    nlohmann::json resArr;
    try {
        mf >> resArr;
    } catch (...) {
        GTAIVAdapter::Log("[Lua] Failed to parse resources_manifest.json");
        return false;
    }
    if (!resArr.is_array()) return false;

    resourcesLoaded_ = true;
    int scriptsRun = 0;
    int uiLoaded = 0;

    // Load natives.lua from synced resources first if available
    for (const auto& resObj : resArr) {
        std::string resName = resObj.value("name", "");
        if (resName.empty() || !resObj.contains("files")) continue;
        for (const auto& fObj : resObj["files"]) {
            std::string rel = fObj.value("path", "");
            if (rel == "natives.lua" || rel == "natives_iv.lua") {
                fs::path fp = cacheRoot / resName / rel;
                if (fs::exists(fp)) {
                    RunFile(fp.string());
                    RestoreFourMGlobals(L_);
                    GTAIVAdapter::Log("[Lua] Loaded natives wrapper (FourM globals restored) from " + resName + "/" + rel);
                }
            }
        }
    }

    for (const auto& resObj : resArr) {
        ExecuteSingleResource(resObj.dump(), cacheDir, scriptsRun, uiLoaded);
    }

    SetCurrentResource("fourm");
    DispatchNetEvent("playerActivated", "[]");
    DispatchNetEvent("playerSpawned", "[]");
    // Activation is server-owned and may wait for account authentication.
    GTAIVAdapter::Log("[Lua] Executed " + std::to_string(scriptsRun) + " client scripts, " +
                      std::to_string(uiLoaded) + " NUI pages from " + cacheDir);
    return true;
}

void ClientLuaRuntime::Tick(uint64_t nowMs) {
    if (!L_) return;

    {
        HWND gw = static_cast<HWND>(adapter_.GetGameWindowHandle());
        HWND fg = GetForegroundWindow();
        HWND root = gw ? GetAncestor(gw, GA_ROOT) : nullptr;
        bool fgOk = (gw && fg == gw) || (root && fg == root);
        RefreshFrameKeyEdges(fgOk && !adapter_.IsInputCaptured());
    }

    static bool s_firstTick = true;
    if (s_firstTick) GTAIVAdapter::Log("[Lua] First Tick enter (threads=" + std::to_string(threads_.size()) + ")");

    // Drain NUI callbacks on the Lua thread
    std::vector<PendingNuiCb> cbs;
    {
        std::lock_guard<std::mutex> lk(nuiCbMutex_);
        cbs.swap(pendingNuiCbs_);
    }
    for (const auto& cb : cbs) {
        GTAIVAdapter::Log("[UserAction] NUI callback res=" + cb.resName + " cb=" + cb.cbName);
        auto it = nuiCallbacks_.find(cb.resName + "/" + cb.cbName);
        if (it != nuiCallbacks_.end()) {
            // A callback may Wait for a model. Resume it like a script event so
            // that it cannot spin in a non-yieldable call on the game thread.
            lua_State* co = lua_newthread(L_);
            int ref = luaL_ref(L_, LUA_REGISTRYINDEX);
            lua_rawgeti(co, LUA_REGISTRYINDEX, it->second.ref);
            try {
                auto j = nlohmann::json::parse(cb.bodyJson);
                PushJsonToClientLua(co, j);
            } catch (const std::exception&) {
                luaL_unref(L_, LUA_REGISTRYINDEX, ref);
                GTAIVAdapter::Log("[NUI] Invalid callback JSON for " + cb.cbName);
                continue;
            }
            lua_pushinteger(co, cb.request);
            lua_pushcclosure(co, [](lua_State* L) -> int {
                auto request = lua_tointeger(L, lua_upvalueindex(1));
                if (auto* runtime = GetCLR(L); runtime && request) {
                    nlohmann::json result = {{"id", request}, {"data", ClientLuaToJson(L, 1)}};
                    runtime->Nui().PostNuiMessage("__fourm_reply", result.dump());
                    lua_pushinteger(L, 0);
                    lua_replace(L, lua_upvalueindex(1));
                }
                return 0;
            }, 1);
            std::string previous = currentResource_;
            SetCurrentResource(cb.resName);
            int results = 0;
            int status = lua_resume(co, nullptr, 2, &results);
            SetCurrentResource(previous);
            if (status == LUA_YIELD) {
                auto delay = results && lua_isinteger(co,-1) ? lua_tointeger(co,-1) : 0;
                lua_pop(co, results);
                threads_.push_back({ref, co, nowMs + uint64_t(delay > 0 ? delay : 16), cb.resName, cb.resName + "/" + cb.cbName});
                nextThreadWake_ = 0;
            } else {
                if (status != LUA_OK) {
                    const char* err = lua_tostring(co, -1);
                    GTAIVAdapter::Log(std::string("[NUI-CB] ") + (err ? err : "error"));
                }
                luaL_unref(L_, LUA_REGISTRYINDEX, ref);
            }
        }
        if (cb.resName != "login") DispatchNetEvent("__cfx_nui:" + cb.cbName, "[" + cb.bodyJson + "]", cb.resName);
    }

    if (nowMs < nextThreadWake_) return;
    uint64_t nextWake=UINT64_MAX;
    insideTick_ = true;
    for (size_t i = 0; i < threads_.size();) {
        if (nowMs < threads_[i].wakeAtMs) {
            nextWake=std::min(nextWake,threads_[i].wakeAtMs);
            ++i;
            continue;
        }
        lua_State* co = threads_[i].co;
        int ref = threads_[i].ref;
        int nres = 0;
        std::string previous = currentResource_;
        SetCurrentResource(threads_[i].ownerResource);
        auto started=std::chrono::steady_clock::now();
        frameSensitive_ = false;
        int status = lua_resume(co, L_, 0, &nres);
        auto us=uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-started).count());
        auto& cost=luaCosts_[threads_[i].profileName.empty() ? currentResource_ : threads_[i].profileName];
        ++cost.calls; cost.micros+=us; cost.worst=std::max(cost.worst,us);
        SetCurrentResource(previous);
        if (status == LUA_YIELD) {
            lua_Integer waitMs = (nres > 0 && lua_isinteger(co, -1)) ? lua_tointeger(co, -1) : 0;
            lua_pop(co, nres);
            uint64_t effectiveWait = (waitMs > 0) ? static_cast<uint64_t>(waitMs) : (frameSensitive_ ? 0 : 16);
            threads_[i].wakeAtMs = nowMs + effectiveWait;
            nextWake=std::min(nextWake,threads_[i].wakeAtMs);
            ++i;
        } else {
            if (status != LUA_OK) {
                const char* err = lua_tostring(co, -1);
                luaL_traceback(L_, co, err ? err : "Error", 0);
                GTAIVAdapter::Log("[LuaThread] resource=" + threads_[i].ownerResource + " " + lua_tostring(L_, -1));
                lua_pop(L_, 1);
                adapter_.PushConsoleLog(std::string("[LuaThread] ") + (err ? err : "Error"));
            }
            luaL_unref(L_, LUA_REGISTRYINDEX, ref);
            threads_.erase(threads_.begin() + i);
        }
    }
    insideTick_ = false;
    nextThreadWake_=pendingThreads_.empty() ? nextWake : 0;
    if (!profileSince_) profileSince_=nowMs;
    static uint64_t s_resmonSince = 0;
    if (!s_resmonSince) s_resmonSince = nowMs;
    if (nowMs - s_resmonSince >= 500) {
        std::vector<std::pair<std::string, LuaCost>> sorted(luaCosts_.begin(), luaCosts_.end());
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
            return a.second.micros > b.second.micros;
        });
        double secs = std::max(0.1, (nowMs - profileSince_) * 0.001);
        std::vector<std::string> lines;
        for (size_t k = 0; k < std::min<size_t>(6, sorted.size()); ++k) {
            char buf[128];
            double msPerSec = (sorted[k].second.micros * 0.001) / secs;
            double avgUs = sorted[k].second.calls ? (double(sorted[k].second.micros) / sorted[k].second.calls) : 0.0;
            std::snprintf(buf, sizeof(buf), "%-22s %5.2f ms/s | %4.0f us/call (max %lluus)",
                          sorted[k].first.substr(0, 22).c_str(), msPerSec, avgUs,
                          static_cast<unsigned long long>(sorted[k].second.worst));
            lines.emplace_back(buf);
        }
        adapter_.SetResmonLines(lines);
        s_resmonSince = nowMs;
    }
    if(nowMs-profileSince_>=5000) {
        for(const auto& [name,c]:luaCosts_) {
            if(c.micros>=20000 || c.worst>=5000)
                GTAIVAdapter::Log("[LuaPerf] "+name+" calls="+std::to_string(c.calls)+
                    " totalUs="+std::to_string(c.micros)+" worstUs="+std::to_string(c.worst));
        }
        luaCosts_.clear(); profileSince_=nowMs;
    }
    if (!pendingThreads_.empty()) {
        threads_.insert(threads_.end(), pendingThreads_.begin(), pendingThreads_.end());
        pendingThreads_.clear();
    }
    if (s_firstTick) {
        s_firstTick = false;
        GTAIVAdapter::Log("[Lua] First Tick exit (threads=" + std::to_string(threads_.size()) + ")");
    }
}

void ClientLuaRuntime::DispatchNetEvent(const std::string& eventName, const std::string& jsonArgs, const std::string& resourceFilter) {
    if (!L_) return;
    static thread_local int s_eventDepth = 0;
    if (s_eventDepth >= 24) {
        GTAIVAdapter::Log("[Lua] Blocked recursive event >24: " + eventName);
        return;
    }
    struct DepthGuard {
        int& d;
        explicit DepthGuard(int& v) : d(v) { ++d; }
        ~DepthGuard() { --d; }
    } guard(s_eventDepth);

    auto it = eventHandlers_.find(eventName);
    if (it == eventHandlers_.end()) return;

    nlohmann::json args = nlohmann::json::array();
    if (!jsonArgs.empty()) {
        try { args = nlohmann::json::parse(jsonArgs); } catch (const std::exception&) { GTAIVAdapter::Log("[EventErr] Invalid JSON: " + eventName); return; }
    }

    if (!args.is_array() || args.size() > 128) {
        GTAIVAdapter::Log("[EventErr] Invalid arguments: " + eventName);
        return;
    }
    auto refs = it->second;
    for (const auto& handler : refs) {
        if (!resourceFilter.empty() && handler.owner != resourceFilter) continue;
        int ref = handler.ref;
        // Citizen handlers can Wait. Run to first yield synchronously, then schedule.
        lua_State* co = lua_newthread(L_);
        int threadRef = luaL_ref(L_, LUA_REGISTRYINDEX);
        if (!lua_checkstack(co, static_cast<int>(args.size()) + 64)) {
            luaL_unref(L_, LUA_REGISTRYINDEX, threadRef);
            GTAIVAdapter::Log("[EventErr] Lua stack exhausted: " + eventName);
            return;
        }
        lua_rawgeti(co, LUA_REGISTRYINDEX, ref);
        int argCount = 0;
        if (args.is_array()) {
            for (const auto& a : args) {
                PushJsonToClientLua(co, a);
                argCount++;
            }
        }
        int nres = 0;
        std::string previous = currentResource_;
        SetCurrentResource(handler.owner);
        int status = lua_resume(co, nullptr, argCount, &nres);
        SetCurrentResource(previous);
        if (status == LUA_YIELD) {
            auto delay = nres && lua_isinteger(co, -1) ? lua_tointeger(co, -1) : 0;
            lua_pop(co, nres);
            nextThreadWake_=0;
            pendingThreads_.push_back({threadRef, co, UdpSocket::NowMs() +
                static_cast<uint64_t>(delay > 0 ? delay : 16), handler.owner});
            continue;
        }
        if (status != LUA_OK) {
            const char* err = lua_tostring(co, -1);
            luaL_traceback(L_, co, err ? err : "Handler error", 0);
            GTAIVAdapter::Log("[EventErr][" + eventName + "] " + lua_tostring(L_, -1));
            lua_pop(L_, 1);
        }
        luaL_unref(L_, LUA_REGISTRYINDEX, threadRef);
    }
}

static void RestoreFourMGlobals(lua_State* L) {
    // natives_iv.lua overwrites Wait/GetPlayerId/GetPlayerName/etc. with raw RAGE native stubs.
    // Re-register FourM's Lua coroutine & multiplayer implementations immediately after loading natives.
    lua_register(L, "CreateThread", Lua_CreateThread);
    lua_register(L, "Wait", Lua_Wait);
    lua_register(L, "print", Lua_Print);
    lua_register(L, "Print", Lua_Print);
    lua_register(L, "Notify", Lua_Notify);
    lua_register(L, "RegisterNetEvent", Lua_RegisterNetEvent);
    lua_register(L, "RegisterServerEvent", Lua_RegisterNetEvent);
    lua_register(L, "AddEventHandler", Lua_AddEventHandler);
    lua_register(L, "RemoveEventHandler", Lua_RemoveEventHandler);
    lua_register(L, "TriggerEvent", Lua_TriggerEvent);
    lua_register(L, "TriggerServerEvent", Lua_TriggerServerEvent);
    lua_register(L, "SendNUIMessage", Lua_SendNUIMessage);
    lua_register(L, "SendNuiMessage", Lua_SendNUIMessage);
    lua_register(L, "SetNuiFocus", Lua_SetNuiFocus);
    lua_register(L, "RegisterNUICallback", Lua_RegisterNUICallback);
    lua_register(L, "RegisterNuiCallbackType", Lua_RegisterNuiCallbackType);
    lua_register(L, "RegisterCommand", Lua_RegisterCommand);
    lua_register(L, "ExecuteCommand", Lua_ExecuteCommand);
    lua_register(L, "GetCurrentResourceName", Lua_GetCurrentResourceName);
    lua_register(L, "GetPlayerId", Lua_GetPlayerId);
    lua_register(L, "GetPlayerChar", Lua_GetPlayerChar);
    lua_register(L, "GetPlayerName", Lua_GetPlayerName);
    lua_register(L, "GetPlayers", Lua_GetPlayers);
    lua_register(L, "GetPlayerFromServerId", Lua_GetPlayerFromServerId);
    lua_register(L, "GetPlayerServerId", Lua_GetPlayerServerId);
    lua_register(L, "GetHashKey", Lua_GetHashKey);
    lua_register(L, "GetGameTimer", Lua_GetGameTimer);
    lua_register(L, "GetPlayerRoutingBucket", Lua_ClientGetRoutingBucket);
    lua_register(L, "__fourmSetStateBag", Lua_ClientSetStateBagRaw);
    lua_register(L, "__fourmGetStateBag", Lua_ClientGetStateBagRaw);
    lua_register(L, "AddStateBagChangeHandler", Lua_ClientAddStateBagChangeHandler);
    lua_register(L, "RemoveStateBagChangeHandler", Lua_ClientRemoveStateBagChangeHandler);
    lua_register(L, "CreateDui", Lua_CreateDui);
    lua_register(L, "SetDuiUrl", Lua_SetDuiUrl);
    lua_register(L, "DestroyDui", Lua_DestroyDui);
    lua_register(L, "SendDuiMessage", Lua_SendDuiMessage);
    lua_register(L, "DrawDui3D", Lua_DrawDui3D);
    lua_register(L, "AttachDuiToVehicle", Lua_AttachDuiToVehicle);
    lua_register(L, "DetachDui", Lua_DetachDui);
    lua_register(L, "IsDuiAvailable", Lua_IsDuiAvailable);
}

void ClientLuaRuntime::SetLocalStateBag(const std::string& bagName, const std::string& key,
                                        const std::string& valJson, bool replicated) {
    if (bagName.empty() || key.empty()) return;
    if (replicated && sendStateBag_) {
        sendStateBag_(bagName, key, valJson, true);
    }
    DispatchStateBagChange(bagName, key, valJson, replicated);
}

std::string ClientLuaRuntime::GetLocalStateBag(const std::string& bagName, const std::string& key) const {
    auto bit = localStateBags_.find(bagName);
    if (bit == localStateBags_.end()) return {};
    auto kit = bit->second.find(key);
    return (kit != bit->second.end()) ? kit->second : std::string{};
}

uint32_t ClientLuaRuntime::AddStateBagChangeHandler(const std::string& keyFilter, const std::string& bagFilter, int ref) {
    uint32_t c = nextStateBagCookie_++;
    stateBagHandlers_.push_back({c, keyFilter, bagFilter, currentResource_, ref});
    return c;
}

bool ClientLuaRuntime::RemoveStateBagChangeHandler(uint32_t cookie) {
    for (size_t i = 0; i < stateBagHandlers_.size(); ++i) {
        if (stateBagHandlers_[i].cookie == cookie) {
            if (L_) luaL_unref(L_, LUA_REGISTRYINDEX, stateBagHandlers_[i].ref);
            stateBagHandlers_.erase(stateBagHandlers_.begin() + i);
            return true;
        }
    }
    return false;
}

void ClientLuaRuntime::DispatchStateBagChange(const std::string& bagName, const std::string& key,
                                              const std::string& valJson, bool replicated) {
    if (valJson.empty() || valJson == "null") {
        auto bit = localStateBags_.find(bagName);
        if (bit != localStateBags_.end()) {
            bit->second.erase(key);
            if (bit->second.empty()) localStateBags_.erase(bit);
        }
    } else {
        localStateBags_[bagName][key] = valJson;
    }
    if (!L_ || stateBagHandlers_.empty()) return;
    auto handlers = stateBagHandlers_;
    nlohmann::json parsed = nlohmann::json::parse(valJson, nullptr, false);
    for (const auto& h : handlers) {
        if (!h.keyFilter.empty() && h.keyFilter != key) continue;
        if (!h.bagFilter.empty() && bagName.rfind(h.bagFilter, 0) != 0 && h.bagFilter != bagName) continue;
        lua_rawgeti(L_, LUA_REGISTRYINDEX, h.ref);
        lua_pushstring(L_, bagName.c_str());
        lua_pushstring(L_, key.c_str());
        if (!parsed.is_discarded() && !parsed.is_null()) PushJsonToClientLua(L_, parsed, 0);
        else lua_pushnil(L_);
        lua_pushinteger(L_, 0);
        lua_pushboolean(L_, replicated ? 1 : 0);
        std::string previous = currentResource_;
        SetCurrentResource(h.owner);
        if (lua_pcall(L_, 5, 0, 0) != LUA_OK) {
            GTAIVAdapter::Log("[StateBagErr][" + h.owner + "] " + lua_tostring(L_, -1));
            lua_pop(L_, 1);
        }
        SetCurrentResource(previous);
    }
}

} // namespace fourm::client
