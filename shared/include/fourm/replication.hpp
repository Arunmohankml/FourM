#pragma once

#include "common.hpp"
#include "protocol.hpp"
#include "serializer.hpp"

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace fourm {

enum class NetEntityType : uint8_t {
    Player  = 1,
    Vehicle = 2,
    Ped     = 3,
    Object  = 4,
};

// Logical Sync-Tree property group bitmasks (16-bit per entity type)
enum PlayerSyncGroup : uint16_t {
    PSG_NONE        = 0,
    PSG_TRANSFORM   = 1 << 0, // position, heading
    PSG_MOVEMENT    = 1 << 1, // velocity, moveFlags
    PSG_LOCOMOTION  = 1 << 2, // jumping / falling / swimming / crouch flags (subset + z-vel)
    PSG_COMBAT      = 1 << 3, // aimTarget, aiming/firing/reloading/melee
    PSG_WEAPONS     = 1 << 4, // weaponHash, weaponAmmo, clipAmmo
    PSG_HEALTH      = 1 << 5, // health, armor, dead flag
    PSG_ANIMATION   = 1 << 6, // animGroupHash, animNameHash, animPhase, scriptGroup/scriptAnim
    PSG_RAGDOLL     = 1 << 7, // ragdoll flag
    PSG_VEHICLE_OCC = 1 << 8, // vehicleId, seatIndex
    PSG_IDENTITY    = 1 << 9, // modelHash
    PSG_ALL         = 0x03FF,
};

enum VehicleSyncGroup : uint16_t {
    VSG_NONE       = 0,
    VSG_TRANSFORM  = 1 << 0, // position, rotation, quaternion
    VSG_LIN_VEL    = 1 << 1, // linear velocity
    VSG_ANG_VEL    = 1 << 2, // angular velocity
    VSG_CONTROLS   = 1 << 3, // steeringAngle, throttle, brake
    VSG_ENGINE     = 1 << 4, // engineHealth, flags (engine/lights/siren/horn/handbrake/air/upsidedown)
    VSG_HEALTH     = 1 << 5, // health, dead/burning flags
    VSG_DAMAGE     = 1 << 6, // doorDamagedMask, tyreBurstMask
    VSG_DOORS      = 1 << 7, // doorOpenMask, doorAngle[6]
    VSG_OCCUPANTS  = 1 << 8, // driverPlayerId
    VSG_TELEMETRY  = 1 << 9, // fuel, mileage
    VSG_OWNERSHIP  = 1 << 10, // ownerPlayerId, lockStatus
    VSG_APPEARANCE = 1 << 11, // modelHash, colors
    VSG_EXTRAS     = 1 << 12, // windows, extras, livery, dirtLevel
    VSG_ALL        = 0x1FFF,
};

enum PedSyncGroup : uint16_t {
    NSG_NONE      = 0,
    NSG_TRANSFORM = 1 << 0, // position, heading
    NSG_MOVEMENT  = 1 << 1, // velocity, speed, moveFlags
    NSG_TASK      = 1 << 2, // aiTaskId, targetEntityId, ragdoll
    NSG_ANIMATION = 1 << 3, // animGroupHash, animNameHash, animPhase
    NSG_COMBAT    = 1 << 4, // weaponHash
    NSG_HEALTH    = 1 << 5, // health, dead
    NSG_OWNERSHIP = 1 << 6, // ownerPlayerId, authorityEpoch, modelHash
    NSG_ALL       = 0x007F,
};

enum ObjectSyncGroup : uint16_t {
    OSG_NONE      = 0,
    OSG_TRANSFORM = 1 << 0, // position, rotation, quaternion
    OSG_PHYSICS   = 1 << 1, // velocity, angularVelocity, dynamicFlags
    OSG_STATE     = 1 << 2, // modelHash, health, attachedToNetId, ownerPlayerId, authorityEpoch
    OSG_ALL       = 0x0007,
};

// Discrete reliable gameplay events separated from continuous state snapshots
enum class GameEventType : uint16_t {
    WeaponFire      = 1,
    WeaponReload    = 2,
    WeaponSwitch    = 3,
    PlayerJump      = 4,
    VehicleEnter    = 5,
    VehicleExit     = 6,
    VehicleDamage   = 7,
    DoorChange      = 8,
    PlayerDeath     = 9,
    RagdollStart    = 10,
    RagdollStop     = 11,
    AnimTransition  = 12,
    EntityCreate    = 13,
    EntityDestroy   = 14,
    AuthorityChange = 15,
    Explosion       = 16,
    Fire            = 17,
};

struct GameEventMessage {
    GameEventType eventType = GameEventType::WeaponFire;
    uint32_t netId = INVALID_ENTITY_ID;
    uint16_t sourcePlayerId = INVALID_PLAYER_ID;
    uint32_t authorityEpoch = 0;
    uint32_t paramA = 0;
    uint32_t paramB = 0;
    float valueA = 0.0f;
    float valueB = 0.0f;
    Vec3 vecA{};
    Vec3 vecB{};
};

void WriteGameEvent(ByteWriter& w, const GameEventMessage& ev);
bool ReadGameEvent(ByteReader& r, GameEventMessage& ev);

// Dirty mask computation with noise deadbands to suppress stationary micro-jitter
uint16_t ComputePlayerDirtyMask(const PlayerStateSnapshot& prev, const PlayerStateSnapshot& cur);
uint16_t ComputeVehicleDirtyMask(const VehicleStateSnapshot& prev, const VehicleStateSnapshot& cur);
uint16_t ComputePedDirtyMask(const PedStateSnapshot& prev, const PedStateSnapshot& cur);
uint16_t ComputeObjectDirtyMask(const ObjectStateSnapshot& prev, const ObjectStateSnapshot& cur);

// Incremental Sync-Tree delta serialization
void WritePlayerDelta(ByteWriter& w, uint32_t netId, uint32_t stateVersion, uint32_t authorityEpoch,
                      uint16_t dirtyMask, const PlayerStateSnapshot& st);
bool ReadPlayerDelta(ByteReader& r, uint32_t& netId, uint32_t& stateVersion, uint32_t& authorityEpoch,
                     uint16_t& dirtyMask, PlayerStateSnapshot& inOut);

void WriteVehicleDelta(ByteWriter& w, uint32_t netId, uint32_t stateVersion, uint32_t authorityEpoch,
                       uint16_t dirtyMask, const VehicleStateSnapshot& st);
bool ReadVehicleDelta(ByteReader& r, uint32_t& netId, uint32_t& stateVersion, uint32_t& authorityEpoch,
                      uint16_t& dirtyMask, VehicleStateSnapshot& inOut);

void WritePedDelta(ByteWriter& w, uint32_t netId, uint32_t stateVersion, uint32_t authorityEpoch,
                   uint16_t dirtyMask, const PedStateSnapshot& st);
bool ReadPedDelta(ByteReader& r, uint32_t& netId, uint32_t& stateVersion, uint32_t& authorityEpoch,
                  uint16_t& dirtyMask, PedStateSnapshot& inOut);

void WriteObjectDelta(ByteWriter& w, uint32_t netId, uint32_t stateVersion, uint32_t authorityEpoch,
                      uint16_t dirtyMask, const ObjectStateSnapshot& st);
bool ReadObjectDelta(ByteReader& r, uint32_t& netId, uint32_t& stateVersion, uint32_t& authorityEpoch,
                     uint16_t& dirtyMask, ObjectStateSnapshot& inOut);

struct NetEntity {
    uint32_t netId = INVALID_ENTITY_ID;
    NetEntityType type = NetEntityType::Player;
    uint16_t ownerPlayerId = INVALID_PLAYER_ID;
    uint32_t authorityEpoch = 1;
    uint32_t stateVersion = 1;
    uint32_t routingBucket = 0;
    uint64_t createdAtMs = 0;
    uint64_t lastSyncMs = 0;
    uint64_t lastOwnerPacketMs = 0;
    int32_t cellX = 0;
    int32_t cellY = 0;
    bool active = true;

    PlayerStateSnapshot player{};
    VehicleStateSnapshot vehicle{};
    PedStateSnapshot ped{};
    ObjectStateSnapshot object{};

    Vec3 Position() const;
    Vec3 Velocity() const;
    bool IsHighPriority() const;
};

struct ClientEntityBaseline {
    uint32_t netId = INVALID_ENTITY_ID;
    uint32_t lastAckedVersion = 0;
    uint32_t lastSentVersion = 0;
    uint16_t pendingDirtyMask = 0;
    uint64_t lastSentMs = 0;
    uint64_t lastFullSyncMs = 0;
    bool createdOnClient = false;
};

// 2D XY spatial hash grid for O(1) entity updates & local relevance queries
class SpatialGrid {
public:
    explicit SpatialGrid(float cellSize = 100.0f) : cellSize_(cellSize) {}

    void Upsert(uint32_t netId, const Vec3& pos);
    void Remove(uint32_t netId);
    void QueryRadius(const Vec3& center, float radius, std::vector<uint32_t>& outNetIds) const;
    void Clear();

private:
    static uint64_t PackCell(int32_t cx, int32_t cy);
    std::pair<int32_t, int32_t> ToCell(const Vec3& pos) const;

    float cellSize_ = 100.0f;
    std::unordered_map<uint64_t, std::vector<uint32_t>> cells_;
    std::unordered_map<uint32_t, uint64_t> entityCell_;
};

struct ReplicationMetrics {
    uint64_t deltaPacketsSent = 0;
    uint64_t deltaBytesSent = 0;
    uint64_t fullEquivalentBytes = 0;
    uint64_t cloneCreatesSent = 0;
    uint64_t cloneRemovesSent = 0;
    uint64_t eventsSent = 0;
    uint64_t migrationsCount = 0;
    uint64_t rejectedStaleUpdates = 0;
    uint64_t lastTickCpuUs = 0;

    double CompressionRatio() const {
        if (fullEquivalentBytes == 0) return 1.0;
        return static_cast<double>(deltaBytesSent) / static_cast<double>(fullEquivalentBytes);
    }
};

struct ReplicationConfig {
    float playerStreamInDist  = 220.0f;
    float playerStreamOutDist = 260.0f;
    float vehicleStreamInDist = 250.0f;
    float vehicleStreamOutDist = 290.0f;
    float pedStreamInDist     = 175.0f;
    float pedStreamOutDist    = 210.0f;
    float objectStreamInDist  = 175.0f;
    float objectStreamOutDist = 210.0f;

    uint32_t closeIntervalMs  = 25;   // < 45m or combat/jumping/high-speed
    uint32_t midIntervalMs    = 80;   // 45m .. 150m
    uint32_t farIntervalMs    = 250;  // 150m .. streamOut
    uint32_t reconcileMs      = 2500; // periodic reconciliation baseline refresh
    uint32_t ownerTimeoutMs   = 3500; // migrate if owner silent
};

// Unified server-side replication engine: entity registry, sync trees, spatial relevance,
// per-client delta baselines, and authority/migration management.
class ReplicationWorld {
public:
    explicit ReplicationWorld(ReplicationConfig cfg = {}) : cfg_(cfg) {}

    // Entity lifecycle
    NetEntity& UpsertPlayer(uint16_t playerId, const PlayerStateSnapshot& st, uint64_t nowMs);
    NetEntity& UpsertVehicle(uint32_t vehicleId, const VehicleStateSnapshot& st, uint64_t nowMs);
    NetEntity& UpsertPed(uint32_t pedId, const PedStateSnapshot& st, uint64_t nowMs);
    NetEntity& UpsertObject(uint32_t objId, const ObjectStateSnapshot& st, uint64_t nowMs);
    bool RemoveEntity(uint32_t netId);

    // Authoritative updates from an owning client (validates owner + epoch)
    bool ApplyPlayerUpdate(uint16_t senderId, const PlayerStateSnapshot& st, uint64_t nowMs, uint16_t& outDirtyMask);
    bool ApplyVehicleUpdate(uint16_t senderId, const VehicleStateSnapshot& st, uint64_t nowMs, uint16_t& outDirtyMask);
    bool ApplyPedUpdate(uint16_t senderId, uint32_t authorityEpoch, const PedStateSnapshot& st, uint64_t nowMs, uint16_t& outDirtyMask);
    bool ApplyObjectUpdate(uint16_t senderId, uint32_t authorityEpoch, const ObjectStateSnapshot& st, uint64_t nowMs, uint16_t& outDirtyMask);

    // Authority & migration & routing buckets
    bool TransferAuthority(uint32_t netId, uint16_t newOwnerId, uint64_t nowMs);
    bool SetEntityRoutingBucket(uint32_t netId, uint32_t bucket);
    uint32_t GetEntityRoutingBucket(uint32_t netId) const;
    std::vector<uint32_t> HandlePlayerDisconnect(uint16_t playerId, uint64_t nowMs);
    std::vector<uint32_t> RebalanceAuthority(uint64_t nowMs);

    // Per-client relevance & incremental sync generation
    void AddClient(uint16_t clientId);
    void RemoveClient(uint16_t clientId);
    void AckClientBaseline(uint16_t clientId, uint32_t netId, uint32_t ackedVersion);
    void RequestFullBaseline(uint16_t clientId, uint32_t netId);

    struct SyncOutput {
        std::vector<std::vector<uint8_t>> reliableCreates;
        std::vector<std::vector<uint8_t>> reliableRemoves;
        std::vector<std::vector<uint8_t>> deltaRecords; // typed records for CloneBatch / CloneSync
    };
    void BuildClientSync(uint16_t clientId, uint64_t nowMs, SyncOutput& out);

    // Canonical NetID helpers (collision-free across Players, Vehicles, Peds, Objects)
    static constexpr uint32_t PlayerNetId(uint16_t playerId) { return 0x10000000u | playerId; }
    static constexpr uint32_t VehicleNetId(uint32_t vehicleId) { return 0x20000000u | (vehicleId & 0x0FFFFFFFu); }
    static constexpr uint32_t PedNetId(uint32_t pedId) { return 0x30000000u | (pedId & 0x0FFFFFFFu); }
    static constexpr uint32_t ObjectNetId(uint32_t objId) { return 0x40000000u | (objId & 0x0FFFFFFFu); }

    const NetEntity* Find(uint32_t netId) const;
    NetEntity* FindMutable(uint32_t netId);
    bool IsEntityRelevantToClient(uint16_t clientId, uint32_t netId) const;
    size_t EntityCount() const { return entities_.size(); }
    size_t ClientRelevanceCount(uint16_t clientId) const;
    const ReplicationMetrics& Metrics() const { return metrics_; }
    ReplicationMetrics& MutableMetrics() { return metrics_; }

private:
    float StreamInDist(NetEntityType t) const;
    float StreamOutDist(NetEntityType t) const;
    uint32_t DesiredIntervalMs(const NetEntity& e, float distSq) const;
    uint16_t FindBestOwner(const NetEntity& e, uint16_t excludePlayerId) const;

    ReplicationConfig cfg_;
    SpatialGrid grid_{100.0f};
    std::unordered_map<uint32_t, NetEntity> entities_;
    struct AdmissionBudget { uint64_t nextRefill = 0; unsigned remaining = 0; };
    std::unordered_map<uint16_t, AdmissionBudget> admissions_;
    std::vector<std::pair<float,uint32_t>> admissionCandidates_;
    std::unordered_map<uint16_t, std::unordered_map<uint32_t, ClientEntityBaseline>> clientBaselines_;
    std::vector<uint32_t> queryScratch_;
    ReplicationMetrics metrics_;
};

} // namespace fourm
