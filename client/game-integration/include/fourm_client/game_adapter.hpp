#pragma once

#include "fourm/common.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace fourm::client {

enum class GameVersion {
    Unknown = 0,
    IV_1040,
    IV_1070,
    IV_1080,
    IV_CE_12043,
};

struct OverlayChatLine {
    std::string sender;
    std::string message;
    uint64_t timestampMs = 0;
};

struct OverlayPlayerEntry {
    uint16_t id = INVALID_PLAYER_ID;
    std::string name;
    uint32_t pingMs = 0;
};

class IGameAdapter {
public:
    virtual ~IGameAdapter() = default;

    virtual GameVersion GetGameVersion() const = 0;
    virtual std::string GetGameVersionString() const = 0;
    virtual bool Initialize() = 0;
    virtual void Shutdown() = 0;
    virtual void OnGameTick() = 0;

    virtual bool ReadLocalPlayerState(PlayerStateSnapshot& out) = 0;
    virtual void ApplyLocalSpawn(const Vec3& pos, float health) = 0;

    virtual bool SpawnRemotePlayer(uint16_t playerId, const std::string& name, const PlayerStateSnapshot& initial) = 0;
    virtual void UpdateRemotePlayer(uint16_t playerId, const PlayerStateSnapshot& state) = 0;
    virtual void RemoveRemotePlayer(uint16_t playerId) = 0;

    virtual bool CreateNetworkVehicle(const VehicleStateSnapshot& vs) = 0;
    virtual void UpdateNetworkVehicle(const VehicleStateSnapshot& vs) = 0;
    virtual void RemoveNetworkVehicle(uint32_t entityId) = 0;
    virtual void PutPlayerInVehicle(uint16_t playerId, uint32_t entityId, int8_t seat) = 0;

    virtual void SetWeather(int weatherId) = 0;
    virtual void SetTime(int hour, int minute) = 0;
    virtual void FireRemoteWeaponShot(uint16_t shooterId, const Vec3& muzzle, const Vec3& target, uint32_t weaponHash) = 0;
    virtual void PushChatMessage(const std::string& sender, const std::string& msg) = 0;
    virtual void PushNotification(const std::string& text) = 0;
    virtual void SetPlayerList(const std::vector<OverlayPlayerEntry>& list) = 0;
};

} // namespace fourm::client
