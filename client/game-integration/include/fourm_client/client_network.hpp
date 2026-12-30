#pragma once

#include "fourm/common.hpp"
#include "fourm/motion.hpp"
#include "fourm/protocol.hpp"
#include "fourm/replication.hpp"
#include "fourm/udp_socket.hpp"
#include "fourm_client/client_lua.hpp"
#include "fourm_client/discord_rpc.hpp"
#include "fourm_client/gtaiv_adapter.hpp"

#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>

namespace fourm::client {

class ClientNetwork {
public:
    explicit ClientNetwork(GTAIVAdapter& adapter);
    ~ClientNetwork();

    bool Connect(const std::string& host, uint16_t port, const std::string& playerName, const std::string& password);
    void Disconnect();
    void Tick();

    bool IsConnected() const { return connected_.load(); }
    uint16_t LocalPlayerId() const { return localPlayerId_; }
    void SetCacheDir(const std::string& dir) { cacheDir_ = dir; }
    void SendChat(const std::string& text);
    bool EnsureLauncherUi(const std::string& launcherUrl);
    void HideLauncherUi();
    void SyncOverlayBounds();

private:
    void ProcessIncoming(uint64_t nowMs);
    void TickLuaOnGameThread();
    void UpdateOverlayPlayerList();
    void SendReliable(PacketType type, const std::vector<uint8_t>& payload);
    void SendUnreliable(PacketType type, const std::vector<uint8_t>& payload);

    GTAIVAdapter& adapter_;
    ClientLuaRuntime lua_;
    UdpSocket socket_;
    Endpoint serverEp_{};
    ReliablePeer peer_;
    int8_t lastSentSeat_ = -1;
    uint64_t sentStates_ = 0;
    bool platformReady_ = false;
    bool resetLua_ = false;
    void HandleConsoleCommand(const std::string& line);
    std::vector<std::string> commands_;
    std::mutex outboundMutex_;
    std::vector<std::pair<PacketType, std::vector<uint8_t>>> outbound_;
    void QueueReliable(PacketType type, const std::vector<uint8_t>& payload);

    std::atomic<bool> connected_{false};
    bool handshakeSent_ = false;
    bool sentInitialSpawn_ = false;
    uint16_t localPlayerId_ = INVALID_PLAYER_ID;
    uint32_t lastSentVehicleId_ = INVALID_ENTITY_ID;
    uint32_t pendingBindCarHandle_ = 0;
    std::string playerName_;
    std::string password_;
    std::string cacheDir_;

    struct PendingNetEvent {
        std::string name;
        std::string jsonArgs;
    };
    struct PendingStateBag {
        std::string bagName;
        std::string key;
        std::string valJson;
        bool replicated = true;
    };
    struct PendingWorldMotion {
        uint32_t worldId = 0;
        uint32_t epoch = 0;
        Vec3 pos{};
        float heading = 0.0f;
        float speed = 0.0f;
        bool ragdoll = false;
        Vec3 vel{};
        float pitch = 0.0f;
        float roll = 0.0f;
        float health = 100.0f;
        uint16_t flags = 0;
    };
    struct PendingResourceCtrl {
        uint8_t op = 0; // 0=stop, 1=start/reload
        std::string resName;
        std::string manifestJson;
    };
    std::mutex luaQueueMutex_;
    std::vector<PendingNetEvent> pendingNetEvents_;
    std::vector<PendingStateBag> pendingStateBags_;
    std::vector<PendingWorldMotion> pendingWorldMotions_;
    std::vector<PendingResourceCtrl> pendingResourceCtrls_;
    std::vector<std::string> pendingClientCommands_;
    std::atomic<uint32_t> localRoutingBucket_{0};
    bool pendingLoadResources_ = false;
    uint16_t pendingLocalIdForLua_ = 0;
    std::string pendingLocalNameForLua_;

    uint64_t lastSendStateMs_ = 0;
    uint64_t lastHeartbeatStateMs_ = 0;
    PlayerStateSnapshot lastSentPlayerSnap_{};
    VehicleStateSnapshot lastSentVehSnap_{};
    bool hasSentPlayerSnap_ = false;
    bool hasSentVehSnap_ = false;
    uint64_t lastHeartbeatMs_ = 0;
    uint64_t lastRetransmitMs_ = 0;
    uint64_t bytesIn_ = 0, bytesOut_ = 0, lastStatsMs_ = 0;
    uint64_t lastRecvMs_ = 0;

    struct RemoteInterp {
        std::string name;
        MotionTrack<PlayerStateSnapshot> interp;
    };
    struct RemoteVehInterp {
        uint16_t ownerPlayerId = INVALID_PLAYER_ID;
        MotionTrack<VehicleStateSnapshot> interp;
    };
    struct ClientCloneState {
        NetEntityType type = NetEntityType::Player;
        uint32_t lastAppliedVersion = 0;
        uint32_t authorityEpoch = 0;
        PlayerStateSnapshot player{};
        VehicleStateSnapshot vehicle{};
        PedStateSnapshot ped{};
        ObjectStateSnapshot object{};
    };
    void ApplyCloneDeltaRecord(const uint8_t* data, size_t len, uint64_t nowMs, bool isCreate);
    void EmitLocalGameplayEvents(const PlayerStateSnapshot& st);
    std::unordered_map<uint16_t, RemoteInterp> remotePlayers_;
    std::unordered_map<uint32_t, RemoteVehInterp> remoteVehicles_;
    std::unordered_map<uint32_t, ClientCloneState> cloneStates_;
    std::unordered_map<uint32_t, uint32_t> pendingBaselineAcks_;
    uint64_t lastBaselineAckMs_ = 0;
    uint32_t prevLocalWeapon_ = 0;
    uint16_t prevLocalMoveFlags_ = 0;
    std::mutex mutex_;
    DiscordRpcClient discord_;
};

} // namespace fourm::client
