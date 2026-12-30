#pragma once
#include <future>

#include "fourm/common.hpp"
#include "fourm/protocol.hpp"
#include "fourm/replication.hpp"
#include "fourm/serializer.hpp"
#include "fourm/udp_socket.hpp"
#include "fourm_server/config.hpp"
#include "fourm_server/http_discovery.hpp"
#include "fourm_server/resource_manager.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fourm::server {

struct ConnectedPlayer {
    uint16_t id = INVALID_PLAYER_ID;
    Endpoint endpoint;
    std::string name;
    std::string ipString;
    ReliablePeer peer;
    PlayerStateSnapshot state;
    uint64_t connectedAtMs = 0;
    uint64_t lastShotMs = 0;
    uint64_t lastRecvMs = 0;
    uint32_t packetsThisSecond = 0;
    uint64_t rateWindowStartMs = 0;
    int permissionLevel = 0;
    uint32_t routingBucket = 0;
    bool batches = false;
    bool replication = false;
    std::vector<uint8_t> batch;
    bool spawned = false;
    bool dropping = false;
    int loginResult = 0;
    uint64_t nextLoginMs = 0;

    struct PlayerHistSample {
        uint64_t serverMs = 0;
        Vec3 position{};
        Vec3 velocity{};
        uint16_t moveFlags = 0;
    };
    static constexpr size_t HIT_HISTORY_SIZE = 32;
    PlayerHistSample hitHistory[HIT_HISTORY_SIZE]{};
    size_t hitHistoryHead = 0;
    size_t hitHistoryCount = 0;

    struct RecentShot {
        uint64_t serverMs = 0;
        Vec3 muzzle{};
        Vec3 target{};
        uint32_t weaponHash = 0;
    };
    std::vector<RecentShot> recentShots;
};

class Server {
public:
    explicit Server(ServerConfig cfg);
    ~Server();

    bool Start();
    void Tick();
    void Stop();
    bool IsRunning() const { return running_.load(); }

    void RequireLogin() { loginRequired_ = true; }
    void HandleConsoleCommand(const std::string& line);

    // Authoritative game/resource actions
    void BroadcastChat(const std::string& sender, const std::string& text, uint16_t targetPlayer = INVALID_PLAYER_ID);
    void TriggerClientEvent(const std::string& eventName, uint16_t targetPlayer, const std::string& jsonArgs);
    uint32_t CreateServerVehicle(uint32_t modelHash, const Vec3& pos, float heading);
    bool SetPlayerPosition(uint16_t playerId, const Vec3& pos);
    bool SetPlayerHealth(uint16_t playerId, float health);
    void SetWorldState(int hour, int minute, int weather);

    bool KickPlayer(uint16_t playerId, const std::string& reason);
    bool BanPlayer(uint16_t playerId, const std::string& reason);
    bool UnbanIp(const std::string& ip);

    std::vector<ConnectedPlayer> GetPlayersSnapshot();
    bool GetPlayerSnapshot(uint16_t id, ConnectedPlayer& out);
    struct ScriptPlayer {
        uint16_t id;
        Endpoint endpoint;
        std::string name, ipString;
        Vec3 position;
        uint32_t ping;
        bool dropping;
    };
    bool GetScriptPlayer(uint16_t id, ScriptPlayer& out);
    std::vector<uint16_t> GetPlayerIds();
    std::unordered_map<uint32_t, VehicleStateSnapshot> GetVehiclesSnapshot();
    void SetGamemode(const std::string& mode) { cfg_.gamemode = mode; }
    void SetMapname(const std::string& map) { mapname_ = map; }
    const std::string& GetResourcesRoot() const { return cfg_.resourcesDir; }
    const ServerConfig& Config() const { return cfg_; }
    uint16_t BoundPort() const { return cfg_.port; }
    const ReplicationWorld& Replication() const { return repWorld_; }
    ResourceManager& Resources() { return resources_; }

    // Routing Buckets & State Bags
    void SetPlayerRoutingBucket(uint16_t playerId, uint32_t bucket);
    uint32_t GetPlayerRoutingBucket(uint16_t playerId) const;
    void SetEntityRoutingBucket(uint32_t netOrEntityId, uint32_t bucket);
    uint32_t GetEntityRoutingBucket(uint32_t netOrEntityId) const;
    void SetStateBag(const std::string& bagName, const std::string& key, const std::string& valJson,
                     bool replicated, uint16_t sourcePlayer = INVALID_PLAYER_ID);
    std::string GetStateBag(const std::string& bagName, const std::string& key) const;

    // Bridge ambient shared-world peds & traffic into ReplicationWorld CloneBatch
    bool IsPlayerReplication(uint16_t playerId) const;
    void SyncWorldPedState(uint32_t pedId, uint16_t ownerId, uint32_t modelHash, const Vec3& pos, float heading,
                           const Vec3& vel, float speed, uint16_t moveFlags, uint32_t aiTaskId, bool ragdoll, float health, bool dead);
    void SyncWorldTrafficState(uint32_t worldId, uint16_t ownerId, uint32_t modelHash, const Vec3& pos, float heading,
                               float pitch, float roll, const Vec3& vel, float health, uint16_t flags, uint16_t epoch);
    void RemoveWorldEntity(const std::string& kind, uint32_t worldId);
    void BroadcastResourceControl(uint8_t op, const std::string& resName);
    bool SamplePlayerHistoryPos(uint16_t playerId, uint64_t targetMs, Vec3& outPos) const;

private:
    std::future<int> loginWork_;
    uint16_t loginPlayer_ = INVALID_PLAYER_ID;
    bool loginRequired_ = false;
    void WriteWorldState(ByteWriter& writer, uint64_t now) const;
    static void RecordPlayerSample(ConnectedPlayer& p, uint64_t nowMs);
    static bool SamplePlayerAtTime(const ConnectedPlayer& p, uint64_t targetMs, Vec3& outPos);
    static float DistancePointToSegmentSq(const Vec3& pt, const Vec3& a, const Vec3& b);
    void PublishOwner(VehicleStateSnapshot& vehicle);
    void ReleaseSeat(ConnectedPlayer& player); // Requires mutex_.
    void Activate(uint16_t id, const std::string& name);
    void ProcessIncomingPackets(uint64_t nowMs);
    void HandlePacket(const Endpoint& src, const PacketHeader& hdr, const uint8_t* payload, size_t payloadLen, uint64_t nowMs);
    void BroadcastReliable(PacketType type, const std::vector<uint8_t>& payload, uint16_t excludeId = INVALID_PLAYER_ID);
    void SendReliableTo(ConnectedPlayer& p, PacketType type, const std::vector<uint8_t>& payload);
    void QueueState(ConnectedPlayer& p, PacketType type, const std::vector<uint8_t>& data);
    void SendUnreliableTo(ConnectedPlayer& p, PacketType type, const std::vector<uint8_t>& payload);
    void DisconnectPlayer(uint16_t playerId, const std::string& reason);

    void LoadBans();
    void SaveBans();
    std::string BuildInfoJson();
    std::string BuildPlayersJson();

    ServerConfig cfg_;
    UdpSocket socket_;
    HttpDiscoveryServer http_;
    ResourceManager resources_;
    std::atomic<bool> running_{false};

    std::mutex mutex_;
    std::unordered_map<uint16_t, ConnectedPlayer> players_;
    std::unordered_map<Endpoint, uint16_t, EndpointHash> endpointToId_;
    std::unordered_map<uint32_t, VehicleStateSnapshot> vehicles_;
    std::unordered_set<std::string> bannedIps_;
    uint16_t nextPlayerId_ = 1;
    uint32_t nextEntityId_ = 1;
    struct Cadence {
        std::vector<uint8_t> previous;
        uint64_t lastChange = 0, lastFar = 0, lastNear = 0, transition = 0;
        unsigned Due(uint64_t now, const std::vector<uint8_t>& body, uint64_t key) {
            // Compare canonical serialized fields, excluding the source clock.
            bool changed = body != previous;
            bool immediate = previous.empty() || key != transition || (changed && now-lastChange >= 120);
            if (changed) { previous = body; lastChange = now; transition = key; }
            unsigned mask = 0;
            if (changed || now-lastNear >= 400) { mask |= 1; lastNear = now; }
            if (immediate || (now-lastFar >= 120 && lastChange > lastFar) || now-lastFar >= 400) {
                mask |= 2; lastFar = now;
            }
            return mask;
        }
    };
    std::unordered_map<uint16_t,Cadence> pedRates_;
    struct VehicleCadence : Cadence {
        // A simulator's game clock may start hours before or after its
        // predecessor's. Preserve source spacing on a single relay timeline.
        uint32_t sourceTime = 0;
        bool anchored = false;
        uint32_t Stamp(uint32_t previousTime, uint32_t source, uint32_t now) {
            uint32_t elapsed = source - sourceTime;
            sourceTime = source;
            uint32_t candidate = previousTime + elapsed;
            int32_t skew = static_cast<int32_t>(candidate - now);
            if (!anchored || elapsed > 800 || !elapsed || skew > 150 || skew < -150)
                candidate = now;
            anchored = true;
            return static_cast<int32_t>(candidate - previousTime) > 0 ? candidate : previousTime + 1;
        }
    };
    std::unordered_map<uint32_t,VehicleCadence> carRates_;
    std::unordered_map<uint32_t, uint64_t> lastImpactPairMs_;
    std::unordered_map<uint16_t, uint64_t> lastVehCreateMs_;
    struct RecentExplosion { Vec3 pos{}; uint64_t stampMs = 0; };
    std::vector<RecentExplosion> recentExplosions_;
    uint64_t sampleStart_ = 0, tickCount_ = 0, windowBytes_ = 0, windowSnapshots_ = 0;
    uint64_t lastSnapshotBroadcastMs_ = 0;
    uint64_t lastRebalanceMs_ = 0;
    uint64_t lastWorldSyncMs_ = 0;
    uint64_t lastRetransmitMs_ = 0;
    uint64_t startTimeMs_ = 0, worldClockMs_ = 0;
    std::string mapname_ = "Liberty City";
    ReplicationWorld repWorld_;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> stateBags_;
};

} // namespace fourm::server
