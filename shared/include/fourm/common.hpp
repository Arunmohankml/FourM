#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <cmath>

namespace fourm {

constexpr uint32_t PROTOCOL_MAGIC = 0x464F5552; // 'FOUR'
constexpr uint16_t PROTOCOL_VERSION = 2;
constexpr size_t MAX_PACKET_SIZE = 1400;
constexpr uint16_t DEFAULT_PORT = 30120;
constexpr uint16_t INVALID_PLAYER_ID = 0xFFFF;
constexpr uint32_t INVALID_ENTITY_ID = 0xFFFFFFFF;
constexpr size_t MAX_PLAYERS_HARD = 64;

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }

    float LengthSq() const { return x * x + y * y + z * z; }
    float Length() const { return std::sqrt(LengthSq()); }
};

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;

    float NormSq() const { return x * x + y * y + z * z + w * w; }

    Quat Normalized() const {
        float n = std::sqrt(NormSq());
        if (n < 1e-6f) return {0.0f, 0.0f, 0.0f, 1.0f};
        float inv = 1.0f / n;
        return {x * inv, y * inv, z * inv, w * inv};
    }

    bool IsFinite() const {
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::isfinite(w);
    }

    static Quat Slerp(const Quat& qa, const Quat& qb, float t) {
        Quat a = qa.Normalized();
        Quat b = qb.Normalized();
        float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
        if (dot < 0.0f) {
            dot = -dot;
            b = {-b.x, -b.y, -b.z, -b.w};
        }
        if (dot > 0.9995f) {
            return Quat{
                a.x + (b.x - a.x) * t,
                a.y + (b.y - a.y) * t,
                a.z + (b.z - a.z) * t,
                a.w + (b.w - a.w) * t
            }.Normalized();
        }
        if (dot > 1.0f) dot = 1.0f;
        float theta0 = std::acos(dot);
        float theta = theta0 * t;
        float sinTheta0 = std::sin(theta0);
        if (std::abs(sinTheta0) < 1e-6f) return a;
        float s0 = std::cos(theta) - dot * (std::sin(theta) / sinTheta0);
        float s1 = std::sin(theta) / sinTheta0;
        return Quat{
            a.x * s0 + b.x * s1,
            a.y * s0 + b.y * s1,
            a.z * s0 + b.z * s1,
            a.w * s0 + b.w * s1
        }.Normalized();
    }
};

inline Vec3 Lerp(const Vec3& a, const Vec3& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

inline float LerpF(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float LerpAngleDeg(float a, float b, float t) {
    float diff = std::remainder(b - a, 360.f);
    return a + diff * t;
}

enum PlayerMoveFlags : uint16_t {
    PMF_NONE         = 0,
    PMF_WALKING      = 1 << 0,
    PMF_RUNNING      = 1 << 1,
    PMF_SPRINTING    = 1 << 2,
    PMF_JUMPING      = 1 << 3,
    PMF_AIMING       = 1 << 4,
    PMF_CROUCHING    = 1 << 5,
    PMF_DEAD         = 1 << 6,
    PMF_IN_VEHICLE   = 1 << 7,
    PMF_FIRING       = 1 << 8,
    PMF_MELEE        = 1 << 9,
    PMF_SWIMMING     = 1 << 10,
    PMF_FALLING      = 1 << 11,
    PMF_ENTERING_VEH = 1 << 12,
    PMF_EXITING_VEH  = 1 << 13,
    PMF_RELOADING    = 1 << 14,
    PMF_RAGDOLL      = 1 << 15,
};

enum VehicleFlags : uint16_t {
    VF_NONE       = 0,
    VF_ENGINE_ON  = 1 << 0,
    VF_LIGHTS_ON  = 1 << 1,
    VF_SIREN_ON   = 1 << 2,
    VF_HORN_ON    = 1 << 3,
    VF_HANDBRAKE  = 1 << 4,
    VF_LOCKED     = 1 << 5,
    VF_BURNING    = 1 << 6,
    VF_DEAD       = 1 << 7,
    VF_IN_AIR          = 1 << 8,
    VF_UPSIDEDOWN      = 1 << 9,
    VF_SIREN_NO_DRIVER = 1 << 10,
    VF_INTERIOR_LIGHT  = 1 << 11,
    VF_ALARM           = 1 << 12,
    VF_IN_WATER        = 1 << 13,
};

enum PlayerExtraFlags : uint8_t {
    PEF_NONE       = 0,
    PEF_CLIMBING   = 1 << 0,
    PEF_DRIVEBY    = 1 << 1,
    PEF_APPEARANCE = 1 << 2,
    PEF_COVER      = 1 << 3,
    PEF_INVISIBLE  = 1 << 4,
};

struct PlayerAppearance {
    uint8_t drawable[11] = {};
    uint8_t texture[11]  = {};
    int8_t  propIndex[3] = {-1, -1, -1};
    uint8_t propTex[3]   = {};
    uint32_t hash = 0;
};

inline bool ValidAnimLabel(const std::string& label) {
    return !label.empty() && label.size() <= 63 &&
        label.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789@_- ") == std::string::npos;
}

enum PlayerAnimFlags : uint16_t {
    PAF_NONE       = 0,
    PAF_UPPER_BODY = 1 << 0, // Upper-body / secondary layer blend (walk/run while drinking, calling, cuffing, pointing)
    PAF_LOOP       = 1 << 1,
    PAF_HOLD_LAST  = 1 << 2,
};

struct PlayerStateSnapshot {
    uint16_t playerId = INVALID_PLAYER_ID;
    uint32_t timestampMs = 0;
    Vec3 position;
    Vec3 velocity;
    Vec3 aimTarget;
    float heading = 0.0f;
    float health = 100.0f;
    float armor = 0.0f;
    uint32_t modelHash = 0;
    uint32_t weaponHash = 0;
    uint32_t weaponAmmo = 0;
    uint32_t vehicleId = INVALID_ENTITY_ID;
    int8_t seatIndex = -1;
    uint16_t moveFlags = PMF_NONE;
    uint32_t animGroupHash = 0;
    uint32_t animNameHash = 0;
    uint16_t animPhase = 0;
    uint16_t clipAmmo = 0xffff; // unknown on legacy peers
    uint8_t extraFlags = PEF_NONE;
    PlayerAppearance appearance{};
    float animBlendIn = 8.0f;
    float animSpeed = 1.0f;
    uint16_t animFlags = PAF_NONE;
    float animStartPhase = 0.0f;
    std::string scriptGroup, scriptAnim;
};

struct VehicleStateSnapshot {
    uint32_t entityId = INVALID_ENTITY_ID;
    uint32_t modelHash = 0;
    uint16_t ownerPlayerId = INVALID_PLAYER_ID;
    uint16_t driverPlayerId = INVALID_PLAYER_ID;
    uint32_t timestampMs = 0;
    Vec3 position;
    Vec3 rotation; // Euler degrees (pitch, roll, yaw)
    Quat quaternion;
    Vec3 velocity;
    Vec3 angularVelocity;
    float health = 1000.0f;
    float engineHealth = 1000.0f;
    float steeringAngle = 0.0f;
    float throttle = 0.0f;
    float brake = 0.0f;
    uint8_t colorPrimary = 0;
    uint8_t colorSecondary = 0;
    uint8_t colorExtra1 = 0;
    uint8_t colorExtra2 = 0;
    uint8_t doorOpenMask = 0;
    uint8_t doorDamagedMask = 0;
    uint8_t doorAngle[6] = {0, 0, 0, 0, 0, 0};
    uint8_t tyreBurstMask = 0;
    uint8_t lockStatus = 0;
    uint16_t flags = VF_NONE;
    float fuel = 100.0f;
    float mileage = 0.0f;
    uint8_t windowBrokenMask = 0;
    uint16_t extrasMask = 0;
    uint8_t livery = 0;
    uint8_t dirtLevel = 0;
    uint8_t radioStation = 255;
};

struct PedStateSnapshot {
    uint32_t entityId = INVALID_ENTITY_ID;
    uint32_t modelHash = 0;
    uint16_t ownerPlayerId = INVALID_PLAYER_ID;
    uint32_t authorityEpoch = 0;
    uint32_t timestampMs = 0;
    Vec3 position;
    Vec3 velocity;
    float heading = 0.0f;
    float speed = 0.0f;
    float health = 100.0f;
    uint16_t moveFlags = PMF_NONE;
    uint32_t aiTaskId = 0;
    uint32_t targetEntityId = INVALID_ENTITY_ID;
    uint32_t weaponHash = 0;
    uint32_t animGroupHash = 0;
    uint32_t animNameHash = 0;
    uint16_t animPhase = 0;
    bool ragdoll = false;
    bool dead = false;
};

struct ObjectStateSnapshot {
    uint32_t entityId = INVALID_ENTITY_ID;
    uint32_t modelHash = 0;
    uint16_t ownerPlayerId = INVALID_PLAYER_ID;
    uint32_t authorityEpoch = 0;
    uint32_t timestampMs = 0;
    Vec3 position;
    Vec3 rotation;
    Quat quaternion;
    Vec3 velocity;
    Vec3 angularVelocity;
    float health = 1000.0f;
    uint32_t attachedToNetId = INVALID_ENTITY_ID;
    uint8_t dynamicFlags = 0;
};

inline PlayerStateSnapshot InterpolatePlayerState(const PlayerStateSnapshot& a, const PlayerStateSnapshot& b, float alpha, float extrapSec = 0.0f) {
    PlayerStateSnapshot out = alpha < 1.f ? a : b;
    out.position = Lerp(a.position, b.position, alpha);
    out.velocity = Lerp(a.velocity, b.velocity, alpha);
    out.aimTarget = Lerp(a.aimTarget, b.aimTarget, alpha);
    if (a.animNameHash && a.animNameHash == b.animNameHash && a.animGroupHash == b.animGroupHash &&
        a.animPhase <= b.animPhase) out.animPhase = uint16_t(LerpF(a.animPhase,b.animPhase,alpha));
    out.heading = LerpAngleDeg(a.heading, b.heading, alpha);
    if (extrapSec > 0.0f && (b.moveFlags & PMF_IN_VEHICLE) == 0 && (b.moveFlags & PMF_DEAD) == 0) {
        out.position = out.position + out.velocity * extrapSec;
    }
    return out;
}

inline VehicleStateSnapshot InterpolateVehicleState(const VehicleStateSnapshot& a, const VehicleStateSnapshot& b, float alpha, float extrapSec = 0.0f) {
    VehicleStateSnapshot out = alpha < 1.f ? a : b;
    out.position = Lerp(a.position, b.position, alpha);
    out.rotation.x = LerpAngleDeg(a.rotation.x, b.rotation.x, alpha);
    out.rotation.y = LerpAngleDeg(a.rotation.y, b.rotation.y, alpha);
    out.rotation.z = LerpAngleDeg(a.rotation.z, b.rotation.z, alpha);
    out.quaternion = Quat::Slerp(a.quaternion, b.quaternion, alpha);
    out.velocity = Lerp(a.velocity, b.velocity, alpha);
    out.angularVelocity = Lerp(a.angularVelocity, b.angularVelocity, alpha);
    out.steeringAngle = LerpF(a.steeringAngle, b.steeringAngle, alpha);
    out.throttle = LerpF(a.throttle, b.throttle, alpha);
    out.brake = LerpF(a.brake, b.brake, alpha);
    for (int d = 0; d < 6; ++d) {
        out.doorAngle[d] = static_cast<uint8_t>(std::clamp(LerpF(a.doorAngle[d], b.doorAngle[d], alpha), 0.f, 255.f));
    }
    if (extrapSec > 0.0f && (b.flags & VF_DEAD) == 0) {
        out.position = out.position + out.velocity * extrapSec;
    }
    return out;
}

} // namespace fourm
