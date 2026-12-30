#pragma once

#include "common.hpp"
#include <cstdint>

namespace fourm {

enum class PacketType : uint8_t {
    HandshakeReq     = 1,
    HandshakeAck     = 2,
    Heartbeat        = 3,
    Ack              = 4,
    Disconnect       = 5,

    PlayerJoin       = 10,
    PlayerLeave      = 11,
    PlayerSpawn      = 12,
    PlayerState      = 13,

    VehicleCreate    = 20,
    VehicleDestroy   = 21,
    VehicleState     = 22,
    PlayerEnterVeh   = 23,
    PlayerExitVeh    = 24,

    ChatMessage      = 30,
    NetEvent         = 31,
    WorldSync        = 32,
    WeaponFire       = 33,
    PlayerDamage     = 34,
    StateBatch       = 35,
    NetEventChunk    = 36,

    // OneSync / RAGE:MP hybrid entity replication & event protocol
    CloneCreate      = 40,
    CloneSync        = 41,
    CloneRemove      = 42,
    GameEvent        = 43,
    CloneBatch       = 44,
    BaselineAck      = 45,
    BaselineReq      = 46,
    StateBagUpdate   = 47,
    RoutingBucket    = 48,
    ResourceCtrl     = 49,
};

enum PacketFlags : uint8_t {
    PF_NONE        = 0,
    PF_RELIABLE    = 1 << 0,
    PF_SEQUENCED   = 1 << 1,
    PF_ORDERED     = 1 << 2, // negotiated on handshake, distinct reliable sequence space
    PF_BATCH       = 1 << 3, // client can decode length-prefixed state records
    PF_REPLICATION = 1 << 4, // client supports CloneCreate/CloneSync/CloneRemove/GameEvent
};

#pragma pack(push, 1)
struct PacketHeader {
    uint32_t magic = PROTOCOL_MAGIC;
    uint16_t version = PROTOCOL_VERSION;
    uint8_t type = 0;
    uint8_t flags = 0;
    uint16_t seq = 0;
    uint16_t ack = 0;
    uint16_t payloadSize = 0;
    uint16_t reserved = 0;
};
#pragma pack(pop)

static_assert(sizeof(PacketHeader) == 16, "PacketHeader must be 16 bytes");

inline bool ValidateHeader(const PacketHeader& hdr, size_t totalBytes) {
    if (totalBytes < sizeof(PacketHeader) || totalBytes > MAX_PACKET_SIZE) {
        return false;
    }
    if (hdr.magic != PROTOCOL_MAGIC || hdr.version != PROTOCOL_VERSION) {
        return false;
    }
    if (sizeof(PacketHeader) + hdr.payloadSize != totalBytes) {
        return false;
    }
    return true;
}

} // namespace fourm
