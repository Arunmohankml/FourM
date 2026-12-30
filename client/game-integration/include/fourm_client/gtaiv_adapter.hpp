#pragma once

#include "fourm_client/game_adapter.hpp"
#include "fourm/motion.hpp"
#include "fourm/clips.hpp"
#include "fourm/model_requests.hpp"
#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace fourm::client {

// Clean-room RAGE IV scrNativeCallContext (matches GTA IV x86 native ABI)
struct alignas(16) NativeCallContext {
    void* returnVal = nullptr;
    uint32_t argCount = 0;
    void* args = nullptr;
    uint32_t dataCount = 0;
    float* vectorOutputs[4]{};
    float vectorValues[4][4]{};
    void FinishVectors() {
        while (dataCount && dataCount <= 4) {
            auto slot = --dataCount;
            if (vectorOutputs[slot])
                for (unsigned axis = 0; axis < 3; ++axis)
                    vectorOutputs[slot][axis] = vectorValues[slot][axis];
        }
    }
};
static_assert(offsetof(NativeCallContext, vectorValues) == 0x20);

using NativeHandlerFn = void(__cdecl*)(NativeCallContext*);

class GTAIVAdapter final : public IGameAdapter {
public:
    GTAIVAdapter();
    ~GTAIVAdapter() override;

    static void ApplyEarlyPatches();
    static void RegisterStreamedAssets(const std::string& cacheDir);
    static void Log(const std::string& msg);
    static const char* GetCurrentSyncPhase();
    static uint32_t GetLastNativeHash();
    static bool IsInsideSehGuard();
    static void RecordNativeTrace(uint32_t hash);
    static void SetCurrentLuaResource(const char* name);
    static const char* GetCurrentLuaResource();

    GameVersion GetGameVersion() const override { return version_; }
    std::string GetGameVersionString() const override;
    bool Initialize() override;
    void Shutdown() override;
    void OnGameTick() override;

    bool ReadLocalPlayerState(PlayerStateSnapshot& out) override;
    void ApplyLocalSpawn(const Vec3& pos, float health) override;
    bool ConsumeLocalShot(Vec3& muzzle, Vec3& target, uint32_t& weaponHash);
    bool ConsumeVehicleCreateRequest(VehicleStateSnapshot& vs, uint32_t& localCarHandle);
    bool ConsumeLocalVehicleState(VehicleStateSnapshot& vs);
    void SetLocalAuthority(uint32_t id, bool owned);
    void BindCreatedVehicle(uint32_t localCarHandle, const VehicleStateSnapshot& vs);

    bool SpawnRemotePlayer(uint16_t playerId, const std::string& name, const PlayerStateSnapshot& initial) override;
    void UpdateRemotePlayer(uint16_t playerId, const PlayerStateSnapshot& state) override;
    void RemoveRemotePlayer(uint16_t playerId) override;

    bool CreateNetworkVehicle(const VehicleStateSnapshot& vs) override;
    void UpdateNetworkVehicle(const VehicleStateSnapshot& vs) override;
    void RemoveNetworkVehicle(uint32_t entityId) override;
    void PutPlayerInVehicle(uint16_t playerId, uint32_t entityId, int8_t seat) override;

    void SetWeather(int weatherId) override;
    void SetTime(int hour, int minute) override;
    void FireRemoteWeaponShot(uint16_t shooterId, const Vec3& muzzle, const Vec3& target, uint32_t weaponHash) override;
    void PushChatMessage(const std::string& sender, const std::string& msg) override;
    void PushNotification(const std::string& text) override;
    void SetPlayerList(const std::vector<OverlayPlayerEntry>& list) override;

    struct LocalImpactReport {
        uint16_t victimId = 0;
        uint8_t hitKind = 0; // 1=melee, 2=bullet, 3=vehicle
        uint32_t weaponHash = 0;
        float damage = 0.0f;
        Vec3 impulse{};
    };
    struct RemoteImpactEvent {
        uint16_t attackerId = 0;
        uint8_t hitKind = 0;
        uint32_t weaponHash = 0;
        float damage = 0.0f;
        Vec3 impulse{};
        uint64_t receivedMs = 0;
    };
    bool ConsumeLocalImpact(LocalImpactReport& out);
    void PushIncomingImpact(uint16_t attackerId, float damage, uint32_t weaponHash, uint8_t hitKind, const Vec3& impulse);

    struct LocalExplosionReport {
        Vec3 position{};
        uint32_t expType = 0;
        float radius = 1.0f;
    };
    struct LocalVehDamageReport {
        uint32_t vehNetId = INVALID_ENTITY_ID;
        Vec3 offset{};
        float damage = 0.0f;
    };
    bool ConsumeLocalExplosion(LocalExplosionReport& out);
    void TriggerRemoteExplosion(const Vec3& pos, uint32_t expType, float radius);
    bool ConsumeLocalVehDamage(LocalVehDamageReport& out);
    void ApplyRemoteVehDamage(uint32_t vehNetId, const Vec3& offset, float damage);

    // Overlay / Input state accessed from DX9 EndScene & WndProc hooks
    void RenderOverlay(void* d3dDevice);
    void OnDeviceLost();
    bool HandleWindowMessage(unsigned int msg, uintptr_t wParam, intptr_t lParam);
    void SetChatSubmitCallback(std::function<void(const std::string&)> cb) { onChatSubmit_ = std::move(cb); }
    void SetConsoleCommandCallback(std::function<void(const std::string&)> cb) { onConsoleCmd_ = std::move(cb); }
    void SetGameTickCallback(std::function<void()> cb) { onGameTick_ = std::move(cb); }
    void PushConsoleLog(const std::string& line);
    NativeHandlerFn ResolveNative(uint32_t hash);
    void EnableNativeFinder(uintptr_t addr) { findNativeAddr_ = addr; }
    void SyncRemoteEntitiesOnGameThread();
    void* GetGameWindowHandle() const;
    bool PollGameWindow();
    void SetLauncherFrameLoaded(bool loaded) { launcherFrameLoaded_.store(loaded); }
    bool IsLauncherFrameLoaded() const { return launcherFrameLoaded_.load(); }
    static bool GetEmbeddedLogoPng(std::vector<uint8_t>& out);
    uint32_t GetLocalPedHandle() const;
    void ObserveScriptAnimation(uint32_t ped, const char* group, const char* name,
                                float blendIn = 8.0f, float speed = 1.0f,
                                uint16_t animFlags = 0, float startPhase = 0.0f);
    std::vector<uint16_t> ActiveRemoteIds();
    bool IsRemotePlayerActive(uint16_t serverId) const;
    uint32_t GetRemotePedHandle(uint16_t serverId) const;
    std::string GetRemotePlayerName(uint16_t serverId) const;
    std::atomic<bool> hasHtmlChat{false};
    struct OverlayNetTelemetry {
        uint32_t rttMs = 0;
        uint32_t retries = 0;
        uint32_t gaps = 0;
        uint32_t txBytesPerSec = 0;
        uint32_t rxBytesPerSec = 0;
        uint32_t clones = 0;
        uint32_t remotePlayers = 0;
        uint32_t remoteVehicles = 0;
    };
    void SetNetworkTelemetry(const OverlayNetTelemetry& stats);
    void SetResmonLines(const std::vector<std::string>& lines);
    void ToggleNetgraph();

    // 3D Offscreen DUI surfaces
    using DuiFrameFetcherFn = std::function<bool(uint32_t, uint64_t&, int&, int&, std::vector<uint32_t>&)>;
    void SetDuiFrameFetcher(DuiFrameFetcherFn fn);
    void SubmitDui3D(uint32_t duiId, const Vec3& pos, float wMeters, float hMeters, const Vec3& rotDeg, float alpha = 1.0f);
    void AttachDuiToVehicle(uint32_t duiId, uint32_t carHandle, const Vec3& offset, float wMeters, float hMeters, const Vec3& rotDeg, float alpha = 1.0f);
    void DetachDui(uint32_t duiId);
    void RemoveDuiVisual(uint32_t duiId);
    void DeleteScriptEntity(uint8_t kind /*0=car,1=ped,2=obj,3=blip*/, uint32_t handle);
    void ClearDuiVisuals();

    bool IsInputCaptured() const { return chatOpen_ || consoleOpen_; }
    bool IsNativeMenuOpen() const;
    std::pair<int,int> ScriptMenuFrame(const std::string& title, const std::vector<std::string>& items, int page, int pages);
    void CloseScriptMenu();
    void AddScriptMenuWheel(int delta) { menuWheel_.fetch_add(delta); }
    bool ScriptMenuActive() const { return scriptMenuActive_.load(); }
    void SetNuiMouseActive(bool active) { nuiMouseActive_ = active; }
    void SetScriptControlLocked(bool locked) { scriptControlLocked_.store(locked); }
    void SetPreloadStandby(bool standby);
    bool IsPreloadStandby() const { return preloadStandby_.load(); }

private:
    std::atomic<bool> preloadStandby_{false};
    std::atomic<bool> launcherFrameLoaded_{false};
    std::atomic<bool> scriptMenuActive_{false};
    std::atomic<int> menuWheel_{0};
    std::string scriptMenuTitle_;
    std::vector<std::string> scriptMenuItems_;
    int scriptMenuPage_=1, scriptMenuPages_=1, scriptMenuHover_=-1;
    uint64_t scriptMenuUpdated_=0;
    bool menuKeys_[20]={};
    uint64_t metricStart_ = 0, frames_ = 0, deviations_ = 0, hardSnaps_ = 0;
    double syncUs_ = 0, deviationSum_ = 0, worstUs_ = 0;
    struct RemotePedHandle {
        uint32_t nativeHandle = 0;
        uint32_t blipHandle = 0;
        uint32_t requestedModel = 0;
        uint64_t nextSpawnAttemptMs = 0;
        PedDrive drive;
        uint64_t nextAimMs = 0, nextSeatTryMs = 0;
        float playback = 1;
        uint32_t activeClip = 0;
        uint16_t lastStrikePhase = 0;
        uint64_t strikeStartedMs = 0;
        uint64_t lastContactMs = 0;
        uint16_t contactPhase = 0;
        uint32_t contactClip = 0;
        uint64_t nextClipMs = 0;
        uint64_t nextMeleeFallbackMs = 0;
        uint64_t pendingMeleeUntilMs = 0;
        uint64_t enteringHoldUntilMs = 0;
        uint64_t exitHoldUntilMs = 0;
        uint64_t nextJumpTryMs = 0;
        uint64_t standingJumpStartedMs = 0;
        bool standingJumpPlayedFallback = false;
        bool meleeToggle = false;
        bool wasMeleeActive = false;
        uint64_t lastHitSentMs = 0;
        uint32_t lastAmmo = 0;
        uint16_t lastClipAmmo = 0xffff;
        uint64_t nextRagdollMs = 0;
        uint64_t ragdollEndedMs = 0;
        uint64_t nextIdleClearMs = 0;
        uint64_t nextTurnTaskMs = 0;
        float turnTargetHeading = 0.0f;
        bool wasRagdoll = false;
        bool wasTurning = false;
        Vec3 lastAim{};
        bool pendingDelete = false;
        bool wasMoving = false;
        bool wasDead = false;
        bool wasCrouching = false;
        uint32_t lastWeapon = 0;
        uint32_t lastAppearanceHash = 0;
        bool wasReloading = false;
        bool wasInvisible = false;
        uint64_t nextReloadAnimMs = 0;
        uint32_t lastVehicleId = INVALID_ENTITY_ID;
        int8_t lastSeatIndex = -1;
        uint32_t authVehicleId = INVALID_ENTITY_ID;
        int8_t authSeatIndex = -1;
        uint64_t authSetMs = 0;
        std::string name;
        PlayerStateSnapshot targetState;
    };

    struct NetworkVehHandle {
        uint32_t nativeHandle = 0;
        uint32_t requestedModel = 0;
        bool pendingDelete = false;
        int deleteDelayTicks = 0;
        uint64_t lastUpdateMs = 0;
        VehicleKind kind = VehicleKind::Unknown;
        float lastHealth = -1, lastEngineHealth = -1;
        float lastSpeed = 0;
        bool locallyDriven = false, localAuthority = false;
        bool colorsApplied = false;
        bool wasDead = false;
        uint8_t lastColors[4] = {0, 0, 0, 0};
        uint8_t lastDoorOpenMask = 0;
        uint8_t lastDoorDamagedMask = 0;
        uint8_t lastDoorAngle[6] = {0, 0, 0, 0, 0, 0};
        uint8_t lastTyreBurstMask = 0;
        uint8_t lastLockStatus = 0;
        uint16_t lastFlags = VF_NONE;
        uint64_t nextHornMs = 0;
        uint64_t nextBurnoutMs = 0;
        bool wasBurnout = false;
        float lastSteerAngle = 0.0f;
        uint8_t lastWindowBrokenMask = 0;
        uint16_t lastExtrasMask = 0;
        bool extrasApplied = false;
        uint8_t lastLivery = 0;
        uint8_t lastDirtLevel = 0;
        uint64_t nextHandbrakeMs = 0;
        bool wasHandbrake = false;
        uint64_t nextHeliBladesMs = 0;
        uint8_t lastRadioStation = 255;
        VehicleStateSnapshot targetState;
    };

    void DetectVersion();
    bool InstallHooks();
    uintptr_t FindPattern(const uint8_t* pattern, const char* mask) const;
    bool RequestAndCheckModel(uint32_t modelHash);
    ModelRequests modelRequests_;
    bool coalesceModelRequests_ = true;
    friend class ClientLuaRuntime;

    GameVersion version_ = GameVersion::Unknown;
    uintptr_t baseAddr_ = 0;
    size_t imageSize_ = 0;
    bool initialized_ = false;
    bool pendingLocalSpawn_ = false;
    Vec3 pendingSpawnPos_{};
    float pendingSpawnHealth_ = 100.0f;
    int pendingWeather_ = -1;
    int pendingHour_ = -1;
    int pendingMinute_ = -1;
    int syncedWeather_ = -1;
    int syncedHour_ = -1;
    int syncedMinute_ = -1;
    uint64_t syncedTimeAnchorMs_ = 0;
    uint8_t lastSyncedPassRadio_ = 255;
    uint64_t nextWorldLockMs_ = 0;
    uint64_t nextDensitySuppressMs_ = 0;
    uint64_t nextDoorScanMs_ = 0;

    uintptr_t findNativeAddr_ = 0;

    struct PendingShot {
        uint16_t shooter;
        uint64_t created;
        Vec3 muzzle;
        Vec3 target;
        uint32_t weaponHash = 0;
    };

    struct RemoteMeta {
        uint32_t nativeHandle = 0;
        std::string name;
    };
    struct NetOp {
        enum class Kind {
            SpawnRemote, UpdateRemote, RemoveRemote,
            CreateVeh, UpdateVeh, RemoveVeh,
            PutInVeh, BindVeh, SetAuthority,
            RemoteShot, IncomingImpact,
            RemoteExplosion, RemoteVehDamage,
            SetWeather, SetTime, LocalSpawn
        } kind{};
        uint16_t playerId = 0;
        uint32_t entityId = 0;
        uint32_t handle = 0;
        int8_t seat = -1;
        bool flag = false;
        int iArg0 = 0, iArg1 = 0;
        float fArg = 0.0f;
        uint8_t hitKind = 0;
        uint32_t uArg = 0;
        uint64_t stampMs = 0;
        Vec3 vec0{}, vec1{};
        std::string str;
        PlayerStateSnapshot playerState{};
        VehicleStateSnapshot vehState{};
    };

    std::mutex netInMutex_;
    std::vector<NetOp> pendingNetOps_;

    std::mutex outMutex_;
    PlayerStateSnapshot outLocalState_{};
    bool outHasLocalState_ = false;
    VehicleStateSnapshot outLocalVehState_{};
    bool outHasLocalVehState_ = false;
    bool outHasVehCreate_ = false;
    VehicleStateSnapshot outVehCreate_{};
    uint32_t outVehLocalHandle_ = 0;
    std::deque<PendingShot> outShots_;
    std::deque<LocalImpactReport> outImpacts_;
    std::deque<LocalExplosionReport> outExplosions_;
    std::deque<LocalVehDamageReport> outVehDamages_;

    std::mutex uiMutex_;
    std::unordered_map<uint16_t, RemoteMeta> remoteMeta_;

    uint64_t lastLocalContactMs_ = 0;
    uint64_t lastLocalHpDropMs_ = 0;
    uint64_t lastBulletImpactMs_ = 0;
    int lastObservedLocalHp_ = 100;
    uint32_t lastDrivenCarHandle_ = 0;
    Vec3 lastDrivenCarVel_{};
    uint64_t lastDrivenCarMs_ = 0;
    std::deque<LocalImpactReport> localImpacts_;
    std::deque<RemoteImpactEvent> incomingImpacts_;
    std::unordered_map<uint16_t, RemotePedHandle> remotePeds_;
    std::unordered_map<uint32_t, NetworkVehHandle> vehicles_;
    std::vector<PendingShot> pendingShots_;
    std::vector<OverlayChatLine> chatLines_;
    std::vector<OverlayPlayerEntry> playerList_;
    std::string activeNotification_;
    std::atomic<uint64_t> notificationUntilMs_{0};

    std::atomic<bool> chatOpen_{false};
    bool chatSkipNextChar_ = false;
    std::atomic<bool> consoleOpen_{false};
    std::atomic<bool> menuOpen_{false};
    std::atomic<bool> showPlayerList_{false};
    std::atomic<bool> nuiMouseActive_{false};
    std::atomic<bool> scriptControlLocked_{false};
    std::string chatInput_;
    std::string consoleInput_;
    std::vector<std::string> consoleLines_;
    std::function<void(const std::string&)> onChatSubmit_;
    std::function<void(const std::string&)> onConsoleCmd_;
    std::function<void()> onGameTick_;

    // Cached local state read safely on the game thread for the network thread
    ActionCapture actions_;
    std::string scriptGroup_, scriptAnim_;
    float scriptBlendIn_ = 8.0f;
    float scriptSpeed_ = 1.0f;
    uint16_t scriptAnimFlags_ = 0;
    float scriptStartPhase_ = 0.0f;
    PlayerStateSnapshot cachedLocalState_{};
    bool hasCachedLocalState_ = false;
    uint64_t lastLocalSampleMs_ = 0;
    uint64_t nextAmbientClipScanMs_ = 0;
    uint64_t lastLocalVehSampleMs_ = 0;
    Vec3 prevLocalVehRot_{};
    bool hasPrevLocalVehRot_ = false;
    bool localModelApplied_ = false;
    uint64_t nextLocalModelTryMs_ = 0;
    int localModelAttempts_ = 0;

    std::deque<PendingShot> localShots_;
    uint64_t lastLocalShotMs_ = 0;

    std::unordered_map<uint32_t, uint32_t> localCarToNetId_;
    std::unordered_map<uint32_t, uint32_t> requestedCarHandles_;
    bool hasPendingVehCreate_ = false;
    VehicleStateSnapshot pendingVehCreate_{};
    uint32_t pendingVehLocalHandle_ = 0;
    VehicleStateSnapshot cachedLocalVehState_{};
    bool hasCachedLocalVehState_ = false;
    uint32_t pendingPassVeh_ = 0;
    int8_t pendingPassSeat_ = -1;
    uint64_t pendingPassUntilMs_ = 0;
    bool prevFKey_ = false;
    uint64_t fKeyProtectUntilMs_ = 0;
    uint32_t localEnteringVehHandle_ = 0;
    bool localHeadlightsOn_ = false;
    bool prevHKey_ = false;
    uint32_t lastHeadlightCar_ = 0;

    // GTA V-style 0-ammo weapon persistence + dry-fire aim/sound state
    bool prevDryLmb_ = false;
    bool dryAimForced_ = false;
    bool prevSpaceKey_ = false;
    uint64_t localJumpPressedUntilMs_ = 0;
    uint64_t localJumpCooldownUntilMs_ = 0;
    bool prevLocalInAir_ = false;
    bool localJumpDescending_ = false;
    uint64_t localGroundedAtMs_ = 0;
    bool prevMeleeLmb_ = false;
    uint64_t localMeleeEdgeUntilMs_ = 0;
    uint64_t nextAppearanceScanMs_ = 0;
    PlayerAppearance cachedLocalAppearance_{};
    uint16_t prevLocalClipAmmo_ = 0xffff;
    uint32_t prevReloadWeapon_ = 0;
    uint64_t localReloadUntilMs_ = 0;
    uint64_t nextVehExScanMs_ = 0;
    uint32_t lastDamageVehId_ = INVALID_ENTITY_ID;
    float lastDamageVehHp_ = -1.0f;
    std::deque<LocalExplosionReport> localExplosions_;
    std::deque<LocalVehDamageReport> localVehDamages_;
    uint64_t nextExplosionScanMs_ = 0;
    uint64_t lastExplosionEmitMs_ = 0;
    Vec3 lastExplosionPos_{};
    OverlayNetTelemetry netTelemetry_{};
    std::vector<std::string> resmonLines_;
    std::vector<std::string> consoleHistory_;
    int consoleHistoryIdx_ = -1;
    std::string consoleFilter_;

    struct Dui3DDraw {
        uint32_t duiId = 0;
        Vec3 pos{};
        float w = 1.0f;
        float h = 1.0f;
        Vec3 rotDeg{};
        float alpha = 1.0f;
        uint64_t untilMs = 0;
    };
    struct DuiVehAttach {
        uint32_t duiId = 0;
        uint32_t carHandle = 0;
        Vec3 offset{};
        float w = 1.0f;
        float h = 1.0f;
        Vec3 rotDeg{};
        float alpha = 1.0f;
    };
    struct CamSnapshot {
        Vec3 pos{};
        Vec3 rotDeg{};
        float fovDeg = 55.0f;
        bool valid = false;
    };
    DuiFrameFetcherFn duiFetcher_;
    std::unordered_map<uint32_t, Dui3DDraw> duiDraws_;
    std::unordered_map<uint32_t, DuiVehAttach> duiVehAttachments_;
    CamSnapshot duiCam_{};
};

} // namespace fourm::client
