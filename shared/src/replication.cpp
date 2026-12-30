#include "fourm/replication.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace fourm {

namespace {

inline bool ChangedF(float a, float b, float eps) {
    return std::abs(a - b) > eps;
}

inline bool ChangedVec3(const Vec3& a, const Vec3& b, float epsSq) {
    return (a - b).LengthSq() > epsSq;
}

inline bool ChangedQuat(const Quat& a, const Quat& b, float eps) {
    float dot = std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
    return (1.0f - std::min(1.0f, dot)) > eps;
}

inline bool ChangedAngleDeg(float a, float b, float epsDeg) {
    return std::abs(std::remainder(b - a, 360.0f)) > epsDeg;
}

} // namespace

void WriteGameEvent(ByteWriter& w, const GameEventMessage& ev) {
    w.WriteU16(static_cast<uint16_t>(ev.eventType));
    w.WriteU32(ev.netId);
    w.WriteU16(ev.sourcePlayerId);
    w.WriteU32(ev.authorityEpoch);
    w.WriteU32(ev.paramA);
    w.WriteU32(ev.paramB);
    w.WriteF32(ev.valueA);
    w.WriteF32(ev.valueB);
    w.WriteVec3(ev.vecA);
    w.WriteVec3(ev.vecB);
}

bool ReadGameEvent(ByteReader& r, GameEventMessage& ev) {
    ev.eventType = static_cast<GameEventType>(r.ReadU16());
    ev.netId = r.ReadU32();
    ev.sourcePlayerId = r.ReadU16();
    ev.authorityEpoch = r.ReadU32();
    ev.paramA = r.ReadU32();
    ev.paramB = r.ReadU32();
    ev.valueA = r.ReadF32();
    ev.valueB = r.ReadF32();
    ev.vecA = r.ReadVec3();
    ev.vecB = r.ReadVec3();
    return r.Ok();
}

uint16_t ComputePlayerDirtyMask(const PlayerStateSnapshot& prev, const PlayerStateSnapshot& cur) {
    uint16_t m = PSG_NONE;
    if (ChangedVec3(prev.position, cur.position, 0.0025f * 0.0025f) ||
        ChangedAngleDeg(prev.heading, cur.heading, 0.25f)) {
        m |= PSG_TRANSFORM;
    }
    constexpr uint16_t kMoveBits = PMF_WALKING | PMF_RUNNING | PMF_SPRINTING | PMF_IN_VEHICLE | PMF_ENTERING_VEH | PMF_EXITING_VEH;
    if (ChangedVec3(prev.velocity, cur.velocity, 0.02f * 0.02f) ||
        ((prev.moveFlags ^ cur.moveFlags) & kMoveBits) != 0) {
        m |= PSG_MOVEMENT;
    }
    constexpr uint16_t kLocoBits = PMF_JUMPING | PMF_FALLING | PMF_SWIMMING | PMF_CROUCHING;
    if (((prev.moveFlags ^ cur.moveFlags) & kLocoBits) != 0 ||
        ((prev.extraFlags ^ cur.extraFlags) & (PEF_CLIMBING | PEF_DRIVEBY | PEF_COVER | PEF_INVISIBLE)) != 0) {
        m |= PSG_LOCOMOTION;
    }
    constexpr uint16_t kCombatBits = PMF_AIMING | PMF_FIRING | PMF_MELEE | PMF_RELOADING;
    if (((prev.moveFlags ^ cur.moveFlags) & kCombatBits) != 0 ||
        ((cur.moveFlags & (PMF_AIMING | PMF_FIRING)) && ChangedVec3(prev.aimTarget, cur.aimTarget, 0.01f))) {
        m |= PSG_COMBAT;
    }
    if (prev.weaponHash != cur.weaponHash || prev.weaponAmmo != cur.weaponAmmo || prev.clipAmmo != cur.clipAmmo) {
        m |= PSG_WEAPONS;
    }
    if (ChangedF(prev.health, cur.health, 0.1f) ||
        ChangedF(prev.armor, cur.armor, 0.1f) ||
        ((prev.moveFlags ^ cur.moveFlags) & PMF_DEAD) != 0) {
        m |= PSG_HEALTH;
    }
    if (prev.animGroupHash != cur.animGroupHash || prev.animNameHash != cur.animNameHash ||
        prev.animPhase != cur.animPhase || prev.animFlags != cur.animFlags ||
        ChangedF(prev.animSpeed, cur.animSpeed, 0.05f) ||
        prev.scriptGroup != cur.scriptGroup || prev.scriptAnim != cur.scriptAnim) {
        m |= PSG_ANIMATION;
    }
    if (((prev.moveFlags ^ cur.moveFlags) & PMF_RAGDOLL) != 0) {
        m |= PSG_RAGDOLL;
    }
    if (prev.vehicleId != cur.vehicleId || prev.seatIndex != cur.seatIndex) {
        m |= PSG_VEHICLE_OCC;
    }
    if (prev.modelHash != cur.modelHash || prev.appearance.hash != cur.appearance.hash) {
        m |= PSG_IDENTITY;
    }
    return m;
}

uint16_t ComputeVehicleDirtyMask(const VehicleStateSnapshot& prev, const VehicleStateSnapshot& cur) {
    uint16_t m = VSG_NONE;
    if (ChangedVec3(prev.position, cur.position, 0.005f * 0.005f) ||
        ChangedVec3(prev.rotation, cur.rotation, 0.15f * 0.15f) ||
        ChangedQuat(prev.quaternion, cur.quaternion, 0.0005f)) {
        m |= VSG_TRANSFORM;
    }
    if (ChangedVec3(prev.velocity, cur.velocity, 0.02f * 0.02f)) {
        m |= VSG_LIN_VEL;
    }
    if (ChangedVec3(prev.angularVelocity, cur.angularVelocity, 0.02f * 0.02f)) {
        m |= VSG_ANG_VEL;
    }
    if (ChangedF(prev.steeringAngle, cur.steeringAngle, 0.005f) ||
        ChangedF(prev.throttle, cur.throttle, 0.01f) ||
        ChangedF(prev.brake, cur.brake, 0.01f)) {
        m |= VSG_CONTROLS;
    }
    constexpr uint16_t kEngineFlags = VF_ENGINE_ON | VF_LIGHTS_ON | VF_SIREN_ON | VF_HORN_ON | VF_HANDBRAKE | VF_IN_AIR | VF_UPSIDEDOWN | VF_SIREN_NO_DRIVER | VF_INTERIOR_LIGHT | VF_ALARM | VF_IN_WATER;
    if (ChangedF(prev.engineHealth, cur.engineHealth, 0.5f) ||
        ((prev.flags ^ cur.flags) & kEngineFlags) != 0) {
        m |= VSG_ENGINE;
    }
    constexpr uint16_t kHealthFlags = VF_BURNING | VF_DEAD;
    if (ChangedF(prev.health, cur.health, 0.5f) ||
        ((prev.flags ^ cur.flags) & kHealthFlags) != 0) {
        m |= VSG_HEALTH;
    }
    if (prev.doorDamagedMask != cur.doorDamagedMask || prev.tyreBurstMask != cur.tyreBurstMask) {
        m |= VSG_DAMAGE;
    }
    bool doorsChanged = (prev.doorOpenMask != cur.doorOpenMask);
    if (!doorsChanged) {
        for (int i = 0; i < 6; ++i) {
            if (prev.doorAngle[i] != cur.doorAngle[i]) { doorsChanged = true; break; }
        }
    }
    if (doorsChanged) {
        m |= VSG_DOORS;
    }
    if (prev.driverPlayerId != cur.driverPlayerId) {
        m |= VSG_OCCUPANTS;
    }
    if (ChangedF(prev.fuel, cur.fuel, 0.05f) || ChangedF(prev.mileage, cur.mileage, 0.05f)) {
        m |= VSG_TELEMETRY;
    }
    if (prev.ownerPlayerId != cur.ownerPlayerId || prev.lockStatus != cur.lockStatus ||
        ((prev.flags ^ cur.flags) & VF_LOCKED) != 0) {
        m |= VSG_OWNERSHIP;
    }
    if (prev.modelHash != cur.modelHash || prev.colorPrimary != cur.colorPrimary ||
        prev.colorSecondary != cur.colorSecondary || prev.colorExtra1 != cur.colorExtra1 ||
        prev.colorExtra2 != cur.colorExtra2) {
        m |= VSG_APPEARANCE;
    }
    if (prev.windowBrokenMask != cur.windowBrokenMask || prev.extrasMask != cur.extrasMask ||
        prev.livery != cur.livery || prev.dirtLevel != cur.dirtLevel || prev.radioStation != cur.radioStation) {
        m |= VSG_EXTRAS;
    }
    return m;
}

uint16_t ComputePedDirtyMask(const PedStateSnapshot& prev, const PedStateSnapshot& cur) {
    uint16_t m = NSG_NONE;
    if (ChangedVec3(prev.position, cur.position, 0.01f * 0.01f) ||
        ChangedAngleDeg(prev.heading, cur.heading, 0.5f)) {
        m |= NSG_TRANSFORM;
    }
    if (ChangedVec3(prev.velocity, cur.velocity, 0.02f * 0.02f) ||
        ChangedF(prev.speed, cur.speed, 0.05f) || prev.moveFlags != cur.moveFlags) {
        m |= NSG_MOVEMENT;
    }
    if (prev.aiTaskId != cur.aiTaskId || prev.targetEntityId != cur.targetEntityId || prev.ragdoll != cur.ragdoll) {
        m |= NSG_TASK;
    }
    if (prev.animGroupHash != cur.animGroupHash || prev.animNameHash != cur.animNameHash || prev.animPhase != cur.animPhase) {
        m |= NSG_ANIMATION;
    }
    if (prev.weaponHash != cur.weaponHash) {
        m |= NSG_COMBAT;
    }
    if (ChangedF(prev.health, cur.health, 0.5f) || prev.dead != cur.dead) {
        m |= NSG_HEALTH;
    }
    if (prev.ownerPlayerId != cur.ownerPlayerId || prev.authorityEpoch != cur.authorityEpoch || prev.modelHash != cur.modelHash) {
        m |= NSG_OWNERSHIP;
    }
    return m;
}

uint16_t ComputeObjectDirtyMask(const ObjectStateSnapshot& prev, const ObjectStateSnapshot& cur) {
    uint16_t m = OSG_NONE;
    if (ChangedVec3(prev.position, cur.position, 0.005f * 0.005f) ||
        ChangedVec3(prev.rotation, cur.rotation, 0.15f * 0.15f) ||
        ChangedQuat(prev.quaternion, cur.quaternion, 0.0005f)) {
        m |= OSG_TRANSFORM;
    }
    if (ChangedVec3(prev.velocity, cur.velocity, 0.02f * 0.02f) ||
        ChangedVec3(prev.angularVelocity, cur.angularVelocity, 0.02f * 0.02f) ||
        prev.dynamicFlags != cur.dynamicFlags) {
        m |= OSG_PHYSICS;
    }
    if (prev.modelHash != cur.modelHash || ChangedF(prev.health, cur.health, 0.5f) ||
        prev.attachedToNetId != cur.attachedToNetId || prev.ownerPlayerId != cur.ownerPlayerId ||
        prev.authorityEpoch != cur.authorityEpoch) {
        m |= OSG_STATE;
    }
    return m;
}

void WritePlayerDelta(ByteWriter& w, uint32_t netId, uint32_t stateVersion, uint32_t authorityEpoch,
                      uint16_t dirtyMask, const PlayerStateSnapshot& st) {
    w.WriteU8(static_cast<uint8_t>(NetEntityType::Player));
    w.WriteU32(netId);
    w.WriteU32(stateVersion);
    w.WriteU32(authorityEpoch);
    w.WriteU16(dirtyMask);
    w.WriteU32(st.timestampMs);
    w.WriteU16(st.playerId);

    if (dirtyMask & PSG_TRANSFORM) {
        w.WriteVec3Fixed24(st.position, 0.001f);
        w.WriteI16(static_cast<int16_t>(std::lround(std::clamp(st.heading / 0.02f, -32767.0f, 32767.0f))));
    }
    if (dirtyMask & (PSG_MOVEMENT | PSG_LOCOMOTION | PSG_COMBAT | PSG_HEALTH | PSG_RAGDOLL)) {
        w.WriteU16(st.moveFlags);
    }
    if (dirtyMask & PSG_LOCOMOTION) {
        w.WriteU8(st.extraFlags);
    }
    if (dirtyMask & PSG_MOVEMENT) {
        w.WriteVec3Fixed16(st.velocity, 0.005f);
    }
    if (dirtyMask & PSG_COMBAT) {
        w.WriteVec3Fixed24(st.aimTarget, 0.001f);
    }
    if (dirtyMask & PSG_WEAPONS) {
        w.WriteU32(st.weaponHash);
        w.WriteU32(st.weaponAmmo);
        w.WriteU16(st.clipAmmo);
    }
    if (dirtyMask & PSG_HEALTH) {
        w.WriteF32(st.health);
        w.WriteF32(st.armor);
    }
    if (dirtyMask & PSG_ANIMATION) {
        w.WriteU32(st.animGroupHash);
        w.WriteU32(st.animNameHash);
        w.WriteU16(st.animPhase);
        bool hasScript = !st.scriptAnim.empty() && ValidAnimLabel(st.scriptGroup) && ValidAnimLabel(st.scriptAnim);
        w.WriteU8(hasScript ? 1 : 0);
        if (hasScript) {
            w.WriteString(st.scriptGroup, 63);
            w.WriteString(st.scriptAnim, 63);
            w.WriteU16(st.animFlags);
            w.WriteU8(static_cast<uint8_t>(std::lround(std::clamp(st.animBlendIn, 0.0f, 25.5f) * 10.0f)));
            w.WriteU8(static_cast<uint8_t>(std::lround(std::clamp(st.animSpeed, 0.0f, 25.5f) * 10.0f)));
            w.WriteU16(static_cast<uint16_t>(std::lround(std::clamp(st.animStartPhase, 0.0f, 1.0f) * 65535.0f)));
        }
    }
    if (dirtyMask & PSG_VEHICLE_OCC) {
        w.WriteU32(st.vehicleId);
        w.WriteI8(st.seatIndex);
    }
    if (dirtyMask & PSG_IDENTITY) {
        w.WriteU32(st.modelHash);
        w.WriteU32(st.appearance.hash);
        if (st.appearance.hash != 0) {
            for (int c = 0; c < 11; ++c) { w.WriteU8(st.appearance.drawable[c]); w.WriteU8(st.appearance.texture[c]); }
            for (int p = 0; p < 3; ++p) { w.WriteI8(st.appearance.propIndex[p]); w.WriteU8(st.appearance.propTex[p]); }
        }
    }
}

bool ReadPlayerDelta(ByteReader& r, uint32_t& netId, uint32_t& stateVersion, uint32_t& authorityEpoch,
                     uint16_t& dirtyMask, PlayerStateSnapshot& inOut) {
    uint8_t et = r.ReadU8();
    if (et != static_cast<uint8_t>(NetEntityType::Player)) return false;
    netId = r.ReadU32();
    stateVersion = r.ReadU32();
    authorityEpoch = r.ReadU32();
    dirtyMask = r.ReadU16();
    inOut.timestampMs = r.ReadU32();
    inOut.playerId = r.ReadU16();

    if (dirtyMask & PSG_TRANSFORM) {
        inOut.position = r.ReadVec3Fixed24(0.001f);
        inOut.heading = static_cast<float>(r.ReadI16()) * 0.02f;
    }
    if (dirtyMask & (PSG_MOVEMENT | PSG_LOCOMOTION | PSG_COMBAT | PSG_HEALTH | PSG_RAGDOLL)) {
        inOut.moveFlags = r.ReadU16();
    }
    if (dirtyMask & PSG_LOCOMOTION) {
        inOut.extraFlags = r.ReadU8();
    }
    if (dirtyMask & PSG_MOVEMENT) {
        inOut.velocity = r.ReadVec3Fixed16(0.005f);
    }
    if (dirtyMask & PSG_COMBAT) {
        inOut.aimTarget = r.ReadVec3Fixed24(0.001f);
    }
    if (dirtyMask & PSG_WEAPONS) {
        inOut.weaponHash = r.ReadU32();
        inOut.weaponAmmo = r.ReadU32();
        inOut.clipAmmo = r.ReadU16();
    }
    if (dirtyMask & PSG_HEALTH) {
        inOut.health = r.ReadF32();
        inOut.armor = r.ReadF32();
    }
    if (dirtyMask & PSG_ANIMATION) {
        inOut.animGroupHash = r.ReadU32();
        inOut.animNameHash = r.ReadU32();
        inOut.animPhase = r.ReadU16();
        uint8_t hasScript = r.ReadU8();
        if (hasScript) {
            inOut.scriptGroup = r.ReadString(63);
            inOut.scriptAnim = r.ReadString(63);
            inOut.animFlags = r.ReadU16();
            inOut.animBlendIn = static_cast<float>(r.ReadU8()) * 0.1f;
            inOut.animSpeed = static_cast<float>(r.ReadU8()) * 0.1f;
            inOut.animStartPhase = static_cast<float>(r.ReadU16()) / 65535.0f;
            if (!ValidAnimLabel(inOut.scriptGroup) || !ValidAnimLabel(inOut.scriptAnim)) return false;
        } else {
            inOut.scriptGroup.clear();
            inOut.scriptAnim.clear();
            inOut.animFlags = PAF_NONE;
            inOut.animBlendIn = 8.0f;
            inOut.animSpeed = 1.0f;
            inOut.animStartPhase = 0.0f;
        }
    }
    if (dirtyMask & PSG_VEHICLE_OCC) {
        inOut.vehicleId = r.ReadU32();
        inOut.seatIndex = r.ReadI8();
    }
    if (dirtyMask & PSG_IDENTITY) {
        inOut.modelHash = r.ReadU32();
        inOut.appearance.hash = r.ReadU32();
        if (inOut.appearance.hash != 0) {
            for (int c = 0; c < 11; ++c) { inOut.appearance.drawable[c] = r.ReadU8(); inOut.appearance.texture[c] = r.ReadU8(); }
            for (int p = 0; p < 3; ++p) { inOut.appearance.propIndex[p] = r.ReadI8(); inOut.appearance.propTex[p] = r.ReadU8(); }
        }
    }
    return r.Ok();
}

void WriteVehicleDelta(ByteWriter& w, uint32_t netId, uint32_t stateVersion, uint32_t authorityEpoch,
                       uint16_t dirtyMask, const VehicleStateSnapshot& st) {
    w.WriteU8(static_cast<uint8_t>(NetEntityType::Vehicle));
    w.WriteU32(netId);
    w.WriteU32(stateVersion);
    w.WriteU32(authorityEpoch);
    w.WriteU16(dirtyMask);
    w.WriteU32(st.timestampMs);
    w.WriteU32(st.entityId);

    if (dirtyMask & VSG_TRANSFORM) {
        w.WriteVec3Fixed24(st.position, 0.001f);
        w.WriteVec3Fixed16(st.rotation, 0.02f);
        w.WriteQuatCompressed(st.quaternion);
    }
    if (dirtyMask & VSG_LIN_VEL) {
        w.WriteVec3Fixed16(st.velocity, 0.005f);
    }
    if (dirtyMask & VSG_ANG_VEL) {
        w.WriteVec3Fixed16(st.angularVelocity, 0.002f);
    }
    if (dirtyMask & VSG_CONTROLS) {
        int16_t qSteer = static_cast<int16_t>(std::lround(std::clamp(st.steeringAngle / 0.0001f, -32767.0f, 32767.0f)));
        int8_t qThrottle = static_cast<int8_t>(std::lround(std::clamp(st.throttle * 100.0f, -100.0f, 100.0f)));
        uint8_t qBrake = static_cast<uint8_t>(std::lround(std::clamp(st.brake * 200.0f, 0.0f, 200.0f)));
        w.WriteI16(qSteer);
        w.WriteI8(qThrottle);
        w.WriteU8(qBrake);
    }
    if (dirtyMask & (VSG_ENGINE | VSG_HEALTH | VSG_OWNERSHIP)) {
        w.WriteU16(st.flags);
    }
    if (dirtyMask & VSG_ENGINE) {
        w.WriteF32(st.engineHealth);
    }
    if (dirtyMask & VSG_HEALTH) {
        w.WriteF32(st.health);
    }
    if (dirtyMask & VSG_DAMAGE) {
        w.WriteU8(st.doorDamagedMask);
        w.WriteU8(st.tyreBurstMask);
    }
    if (dirtyMask & VSG_DOORS) {
        w.WriteU8(st.doorOpenMask);
        for (int i = 0; i < 6; ++i) w.WriteU8(st.doorAngle[i]);
    }
    if (dirtyMask & VSG_OCCUPANTS) {
        w.WriteU16(st.driverPlayerId);
    }
    if (dirtyMask & VSG_TELEMETRY) {
        w.WriteF32(st.fuel);
        w.WriteF32(st.mileage);
    }
    if (dirtyMask & VSG_OWNERSHIP) {
        w.WriteU16(st.ownerPlayerId);
        w.WriteU8(st.lockStatus);
    }
    if (dirtyMask & VSG_APPEARANCE) {
        w.WriteU32(st.modelHash);
        w.WriteU8(st.colorPrimary);
        w.WriteU8(st.colorSecondary);
        w.WriteU8(st.colorExtra1);
        w.WriteU8(st.colorExtra2);
    }
    if (dirtyMask & VSG_EXTRAS) {
        w.WriteU8(st.windowBrokenMask);
        w.WriteU16(st.extrasMask);
        w.WriteU8(st.livery);
        w.WriteU8(st.dirtLevel);
        w.WriteU8(st.radioStation);
    }
}

bool ReadVehicleDelta(ByteReader& r, uint32_t& netId, uint32_t& stateVersion, uint32_t& authorityEpoch,
                      uint16_t& dirtyMask, VehicleStateSnapshot& inOut) {
    uint8_t et = r.ReadU8();
    if (et != static_cast<uint8_t>(NetEntityType::Vehicle)) return false;
    netId = r.ReadU32();
    stateVersion = r.ReadU32();
    authorityEpoch = r.ReadU32();
    dirtyMask = r.ReadU16();
    inOut.timestampMs = r.ReadU32();
    inOut.entityId = r.ReadU32();

    if (dirtyMask & VSG_TRANSFORM) {
        inOut.position = r.ReadVec3Fixed24(0.001f);
        inOut.rotation = r.ReadVec3Fixed16(0.02f);
        inOut.quaternion = r.ReadQuatCompressed();
    }
    if (dirtyMask & VSG_LIN_VEL) {
        inOut.velocity = r.ReadVec3Fixed16(0.005f);
    }
    if (dirtyMask & VSG_ANG_VEL) {
        inOut.angularVelocity = r.ReadVec3Fixed16(0.002f);
    }
    if (dirtyMask & VSG_CONTROLS) {
        inOut.steeringAngle = static_cast<float>(r.ReadI16()) * 0.0001f;
        inOut.throttle = static_cast<float>(r.ReadI8()) * 0.01f;
        inOut.brake = static_cast<float>(r.ReadU8()) * 0.005f;
    }
    if (dirtyMask & (VSG_ENGINE | VSG_HEALTH | VSG_OWNERSHIP)) {
        inOut.flags = r.ReadU16();
    }
    if (dirtyMask & VSG_ENGINE) {
        inOut.engineHealth = r.ReadF32();
    }
    if (dirtyMask & VSG_HEALTH) {
        inOut.health = r.ReadF32();
    }
    if (dirtyMask & VSG_DAMAGE) {
        inOut.doorDamagedMask = r.ReadU8();
        inOut.tyreBurstMask = r.ReadU8();
    }
    if (dirtyMask & VSG_DOORS) {
        inOut.doorOpenMask = r.ReadU8();
        for (int i = 0; i < 6; ++i) inOut.doorAngle[i] = r.ReadU8();
    }
    if (dirtyMask & VSG_OCCUPANTS) {
        inOut.driverPlayerId = r.ReadU16();
    }
    if (dirtyMask & VSG_TELEMETRY) {
        inOut.fuel = r.ReadF32();
        inOut.mileage = r.ReadF32();
    }
    if (dirtyMask & VSG_OWNERSHIP) {
        inOut.ownerPlayerId = r.ReadU16();
        inOut.lockStatus = r.ReadU8();
    }
    if (dirtyMask & VSG_APPEARANCE) {
        inOut.modelHash = r.ReadU32();
        inOut.colorPrimary = r.ReadU8();
        inOut.colorSecondary = r.ReadU8();
        inOut.colorExtra1 = r.ReadU8();
        inOut.colorExtra2 = r.ReadU8();
    }
    if (dirtyMask & VSG_EXTRAS) {
        inOut.windowBrokenMask = r.ReadU8();
        inOut.extrasMask = r.ReadU16();
        inOut.livery = r.ReadU8();
        inOut.dirtLevel = r.ReadU8();
        inOut.radioStation = r.ReadU8();
    }
    return r.Ok();
}

void WritePedDelta(ByteWriter& w, uint32_t netId, uint32_t stateVersion, uint32_t authorityEpoch,
                   uint16_t dirtyMask, const PedStateSnapshot& st) {
    w.WriteU8(static_cast<uint8_t>(NetEntityType::Ped));
    w.WriteU32(netId);
    w.WriteU32(stateVersion);
    w.WriteU32(authorityEpoch);
    w.WriteU16(dirtyMask);
    w.WriteU32(st.timestampMs);
    w.WriteU32(st.entityId);

    if (dirtyMask & NSG_TRANSFORM) {
        w.WriteVec3Fixed24(st.position, 0.001f);
        w.WriteI16(static_cast<int16_t>(std::lround(std::clamp(st.heading / 0.02f, -32767.0f, 32767.0f))));
    }
    if (dirtyMask & NSG_MOVEMENT) {
        w.WriteVec3Fixed16(st.velocity, 0.005f);
        w.WriteI16(static_cast<int16_t>(std::lround(std::clamp(st.speed / 0.005f, -32767.0f, 32767.0f))));
        w.WriteU16(st.moveFlags);
    }
    if (dirtyMask & NSG_TASK) {
        w.WriteU32(st.aiTaskId);
        w.WriteU32(st.targetEntityId);
        w.WriteU8(st.ragdoll ? 1 : 0);
    }
    if (dirtyMask & NSG_ANIMATION) {
        w.WriteU32(st.animGroupHash);
        w.WriteU32(st.animNameHash);
        w.WriteU16(st.animPhase);
    }
    if (dirtyMask & NSG_COMBAT) {
        w.WriteU32(st.weaponHash);
    }
    if (dirtyMask & NSG_HEALTH) {
        w.WriteF32(st.health);
        w.WriteU8(st.dead ? 1 : 0);
    }
    if (dirtyMask & NSG_OWNERSHIP) {
        w.WriteU16(st.ownerPlayerId);
        w.WriteU32(st.modelHash);
    }
}

bool ReadPedDelta(ByteReader& r, uint32_t& netId, uint32_t& stateVersion, uint32_t& authorityEpoch,
                  uint16_t& dirtyMask, PedStateSnapshot& inOut) {
    uint8_t et = r.ReadU8();
    if (et != static_cast<uint8_t>(NetEntityType::Ped)) return false;
    netId = r.ReadU32();
    stateVersion = r.ReadU32();
    authorityEpoch = r.ReadU32();
    dirtyMask = r.ReadU16();
    inOut.timestampMs = r.ReadU32();
    inOut.entityId = r.ReadU32();
    inOut.authorityEpoch = authorityEpoch;

    if (dirtyMask & NSG_TRANSFORM) {
        inOut.position = r.ReadVec3Fixed24(0.001f);
        inOut.heading = static_cast<float>(r.ReadI16()) * 0.02f;
    }
    if (dirtyMask & NSG_MOVEMENT) {
        inOut.velocity = r.ReadVec3Fixed16(0.005f);
        inOut.speed = static_cast<float>(r.ReadI16()) * 0.005f;
        inOut.moveFlags = r.ReadU16();
    }
    if (dirtyMask & NSG_TASK) {
        inOut.aiTaskId = r.ReadU32();
        inOut.targetEntityId = r.ReadU32();
        inOut.ragdoll = (r.ReadU8() != 0);
    }
    if (dirtyMask & NSG_ANIMATION) {
        inOut.animGroupHash = r.ReadU32();
        inOut.animNameHash = r.ReadU32();
        inOut.animPhase = r.ReadU16();
    }
    if (dirtyMask & NSG_COMBAT) {
        inOut.weaponHash = r.ReadU32();
    }
    if (dirtyMask & NSG_HEALTH) {
        inOut.health = r.ReadF32();
        inOut.dead = (r.ReadU8() != 0);
    }
    if (dirtyMask & NSG_OWNERSHIP) {
        inOut.ownerPlayerId = r.ReadU16();
        inOut.modelHash = r.ReadU32();
    }
    return r.Ok();
}

void WriteObjectDelta(ByteWriter& w, uint32_t netId, uint32_t stateVersion, uint32_t authorityEpoch,
                      uint16_t dirtyMask, const ObjectStateSnapshot& st) {
    w.WriteU8(static_cast<uint8_t>(NetEntityType::Object));
    w.WriteU32(netId);
    w.WriteU32(stateVersion);
    w.WriteU32(authorityEpoch);
    w.WriteU16(dirtyMask);
    w.WriteU32(st.timestampMs);
    w.WriteU32(st.entityId);

    if (dirtyMask & OSG_TRANSFORM) {
        w.WriteVec3Fixed24(st.position, 0.001f);
        w.WriteVec3Fixed16(st.rotation, 0.02f);
        w.WriteQuatCompressed(st.quaternion);
    }
    if (dirtyMask & OSG_PHYSICS) {
        w.WriteVec3Fixed16(st.velocity, 0.005f);
        w.WriteVec3Fixed16(st.angularVelocity, 0.002f);
        w.WriteU8(st.dynamicFlags);
    }
    if (dirtyMask & OSG_STATE) {
        w.WriteU32(st.modelHash);
        w.WriteF32(st.health);
        w.WriteU32(st.attachedToNetId);
        w.WriteU16(st.ownerPlayerId);
    }
}

bool ReadObjectDelta(ByteReader& r, uint32_t& netId, uint32_t& stateVersion, uint32_t& authorityEpoch,
                     uint16_t& dirtyMask, ObjectStateSnapshot& inOut) {
    uint8_t et = r.ReadU8();
    if (et != static_cast<uint8_t>(NetEntityType::Object)) return false;
    netId = r.ReadU32();
    stateVersion = r.ReadU32();
    authorityEpoch = r.ReadU32();
    dirtyMask = r.ReadU16();
    inOut.timestampMs = r.ReadU32();
    inOut.entityId = r.ReadU32();
    inOut.authorityEpoch = authorityEpoch;

    if (dirtyMask & OSG_TRANSFORM) {
        inOut.position = r.ReadVec3Fixed24(0.001f);
        inOut.rotation = r.ReadVec3Fixed16(0.02f);
        inOut.quaternion = r.ReadQuatCompressed();
    }
    if (dirtyMask & OSG_PHYSICS) {
        inOut.velocity = r.ReadVec3Fixed16(0.005f);
        inOut.angularVelocity = r.ReadVec3Fixed16(0.002f);
        inOut.dynamicFlags = r.ReadU8();
    }
    if (dirtyMask & OSG_STATE) {
        inOut.modelHash = r.ReadU32();
        inOut.health = r.ReadF32();
        inOut.attachedToNetId = r.ReadU32();
        inOut.ownerPlayerId = r.ReadU16();
    }
    return r.Ok();
}

Vec3 NetEntity::Position() const {
    switch (type) {
        case NetEntityType::Player:  return player.position;
        case NetEntityType::Vehicle: return vehicle.position;
        case NetEntityType::Ped:     return ped.position;
        case NetEntityType::Object:  return object.position;
    }
    return {};
}

Vec3 NetEntity::Velocity() const {
    switch (type) {
        case NetEntityType::Player:  return player.velocity;
        case NetEntityType::Vehicle: return vehicle.velocity;
        case NetEntityType::Ped:     return ped.velocity;
        case NetEntityType::Object:  return object.velocity;
    }
    return {};
}

bool NetEntity::IsHighPriority() const {
    switch (type) {
        case NetEntityType::Player:
            return (player.moveFlags & (PMF_FIRING | PMF_MELEE | PMF_AIMING | PMF_JUMPING | PMF_RAGDOLL | PMF_RELOADING)) != 0 ||
                   player.velocity.LengthSq() > 4.0f;
        case NetEntityType::Vehicle:
            return vehicle.driverPlayerId != INVALID_PLAYER_ID || vehicle.velocity.LengthSq() > 4.0f;
        case NetEntityType::Ped:
            return ped.ragdoll || ped.speed > 2.5f;
        case NetEntityType::Object:
            return object.velocity.LengthSq() > 0.25f;
    }
    return false;
}

uint64_t SpatialGrid::PackCell(int32_t cx, int32_t cy) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cy);
}

std::pair<int32_t, int32_t> SpatialGrid::ToCell(const Vec3& pos) const {
    return {
        static_cast<int32_t>(std::floor(pos.x / cellSize_)),
        static_cast<int32_t>(std::floor(pos.y / cellSize_))
    };
}

void SpatialGrid::Upsert(uint32_t netId, const Vec3& pos) {
    auto [cx, cy] = ToCell(pos);
    uint64_t key = PackCell(cx, cy);
    auto it = entityCell_.find(netId);
    if (it != entityCell_.end()) {
        if (it->second == key) return;
        auto& oldVec = cells_[it->second];
        for (size_t i = 0; i < oldVec.size(); ++i) {
            if (oldVec[i] == netId) {
                oldVec[i] = oldVec.back();
                oldVec.pop_back();
                break;
            }
        }
        if (oldVec.empty()) cells_.erase(it->second);
        it->second = key;
    } else {
        entityCell_[netId] = key;
    }
    cells_[key].push_back(netId);
}

void SpatialGrid::Remove(uint32_t netId) {
    auto it = entityCell_.find(netId);
    if (it == entityCell_.end()) return;
    auto cit = cells_.find(it->second);
    if (cit != cells_.end()) {
        auto& vec = cit->second;
        for (size_t i = 0; i < vec.size(); ++i) {
            if (vec[i] == netId) {
                vec[i] = vec.back();
                vec.pop_back();
                break;
            }
        }
        if (vec.empty()) cells_.erase(cit);
    }
    entityCell_.erase(it);
}

void SpatialGrid::QueryRadius(const Vec3& center, float radius, std::vector<uint32_t>& outNetIds) const {
    outNetIds.clear();
    int32_t minX = static_cast<int32_t>(std::floor((center.x - radius) / cellSize_));
    int32_t maxX = static_cast<int32_t>(std::floor((center.x + radius) / cellSize_));
    int32_t minY = static_cast<int32_t>(std::floor((center.y - radius) / cellSize_));
    int32_t maxY = static_cast<int32_t>(std::floor((center.y + radius) / cellSize_));
    for (int32_t cx = minX; cx <= maxX; ++cx) {
        for (int32_t cy = minY; cy <= maxY; ++cy) {
            auto it = cells_.find(PackCell(cx, cy));
            if (it == cells_.end()) continue;
            outNetIds.insert(outNetIds.end(), it->second.begin(), it->second.end());
        }
    }
}

void SpatialGrid::Clear() {
    cells_.clear();
    entityCell_.clear();
}

NetEntity& ReplicationWorld::UpsertPlayer(uint16_t playerId, const PlayerStateSnapshot& st, uint64_t nowMs) {
    uint32_t nid = PlayerNetId(playerId);
    auto& e = entities_[nid];
    if (e.netId == INVALID_ENTITY_ID) {
        e.netId = nid;
        e.type = NetEntityType::Player;
        e.ownerPlayerId = playerId;
        e.createdAtMs = nowMs;
        e.stateVersion = 1;
    }
    e.player = st;
    e.player.playerId = playerId;
    e.lastSyncMs = nowMs;
    e.lastOwnerPacketMs = nowMs;
    grid_.Upsert(nid, e.player.position);
    return e;
}

NetEntity& ReplicationWorld::UpsertVehicle(uint32_t vehicleId, const VehicleStateSnapshot& st, uint64_t nowMs) {
    uint32_t nid = VehicleNetId(vehicleId);
    auto& e = entities_[nid];
    bool created = (e.netId == INVALID_ENTITY_ID);
    if (created) {
        e.netId = nid;
        e.type = NetEntityType::Vehicle;
        e.ownerPlayerId = st.ownerPlayerId;
        e.createdAtMs = nowMs;
        e.stateVersion = 1;
    } else {
        uint16_t mask = ComputeVehicleDirtyMask(e.vehicle, st);
        if (mask != VSG_NONE) {
            ++e.stateVersion;
            for (auto& [cid, baselines] : clientBaselines_) {
                if (cid == st.ownerPlayerId && (mask & VSG_OWNERSHIP) == 0) continue;
                auto bit = baselines.find(nid);
                if (bit != baselines.end()) bit->second.pendingDirtyMask |= mask;
            }
        }
    }
    e.vehicle = st;
    e.vehicle.entityId = vehicleId;
    e.ownerPlayerId = st.ownerPlayerId;
    e.lastSyncMs = nowMs;
    grid_.Upsert(nid, e.vehicle.position);
    return e;
}

NetEntity& ReplicationWorld::UpsertPed(uint32_t pedId, const PedStateSnapshot& st, uint64_t nowMs) {
    uint32_t nid = PedNetId(pedId);
    auto& e = entities_[nid];
    bool created = (e.netId == INVALID_ENTITY_ID);
    if (created) {
        e.netId = nid;
        e.type = NetEntityType::Ped;
        e.ownerPlayerId = st.ownerPlayerId;
        e.createdAtMs = nowMs;
        e.stateVersion = 1;
    } else {
        uint16_t mask = ComputePedDirtyMask(e.ped, st);
        if (mask != NSG_NONE) {
            ++e.stateVersion;
            for (auto& [cid, baselines] : clientBaselines_) {
                if (cid == st.ownerPlayerId && (mask & NSG_OWNERSHIP) == 0) continue;
                auto bit = baselines.find(nid);
                if (bit != baselines.end()) bit->second.pendingDirtyMask |= mask;
            }
        }
    }
    e.ped = st;
    e.ped.entityId = pedId;
    e.ownerPlayerId = st.ownerPlayerId;
    e.lastSyncMs = nowMs;
    grid_.Upsert(nid, e.ped.position);
    return e;
}

NetEntity& ReplicationWorld::UpsertObject(uint32_t objId, const ObjectStateSnapshot& st, uint64_t nowMs) {
    uint32_t nid = ObjectNetId(objId);
    auto& e = entities_[nid];
    if (e.netId == INVALID_ENTITY_ID) {
        e.netId = nid;
        e.type = NetEntityType::Object;
        e.ownerPlayerId = st.ownerPlayerId;
        e.createdAtMs = nowMs;
        e.stateVersion = 1;
    }
    e.object = st;
    e.object.entityId = objId;
    e.ownerPlayerId = st.ownerPlayerId;
    e.lastSyncMs = nowMs;
    grid_.Upsert(nid, e.object.position);
    return e;
}

bool ReplicationWorld::RemoveEntity(uint32_t netId) {
    auto it = entities_.find(netId);
    if (it == entities_.end()) return false;
    grid_.Remove(netId);
    entities_.erase(it);
    return true;
}

bool ReplicationWorld::ApplyPlayerUpdate(uint16_t senderId, const PlayerStateSnapshot& st, uint64_t nowMs, uint16_t& outDirtyMask) {
    uint32_t nid = PlayerNetId(senderId);
    auto it = entities_.find(nid);
    if (it == entities_.end()) {
        outDirtyMask = PSG_ALL;
        UpsertPlayer(senderId, st, nowMs);
        for (auto& [cid, baselines] : clientBaselines_) {
            if (cid == senderId) continue;
            auto bit = baselines.find(nid);
            if (bit != baselines.end()) bit->second.pendingDirtyMask |= PSG_ALL;
        }
        return true;
    }
    auto& e = it->second;
    if (e.ownerPlayerId != senderId) {
        ++metrics_.rejectedStaleUpdates;
        return false;
    }
    outDirtyMask = ComputePlayerDirtyMask(e.player, st);
    e.player = st;
    e.player.playerId = senderId;
    e.lastOwnerPacketMs = nowMs;
    if (outDirtyMask != PSG_NONE) {
        ++e.stateVersion;
        e.lastSyncMs = nowMs;
        grid_.Upsert(nid, e.player.position);
        for (auto& [cid, baselines] : clientBaselines_) {
            if (cid == senderId) continue;
            auto bit = baselines.find(nid);
            if (bit != baselines.end()) bit->second.pendingDirtyMask |= outDirtyMask;
        }
    }
    return true;
}

bool ReplicationWorld::ApplyVehicleUpdate(uint16_t senderId, const VehicleStateSnapshot& st, uint64_t nowMs, uint16_t& outDirtyMask) {
    uint32_t nid = VehicleNetId(st.entityId);
    auto it = entities_.find(nid);
    if (it == entities_.end()) {
        ++metrics_.rejectedStaleUpdates;
        return false;
    }
    auto& e = it->second;
    if (e.ownerPlayerId != senderId) {
        ++metrics_.rejectedStaleUpdates;
        return false;
    }
    VehicleStateSnapshot merged = st;
    merged.ownerPlayerId = e.ownerPlayerId;
    merged.driverPlayerId = e.vehicle.driverPlayerId;
    outDirtyMask = ComputeVehicleDirtyMask(e.vehicle, merged);
    e.vehicle = merged;
    e.lastOwnerPacketMs = nowMs;
    if (outDirtyMask != VSG_NONE) {
        ++e.stateVersion;
        e.lastSyncMs = nowMs;
        grid_.Upsert(nid, e.vehicle.position);
        for (auto& [cid, baselines] : clientBaselines_) {
            if (cid == senderId) continue;
            auto bit = baselines.find(nid);
            if (bit != baselines.end()) bit->second.pendingDirtyMask |= outDirtyMask;
        }
    }
    return true;
}

bool ReplicationWorld::ApplyPedUpdate(uint16_t senderId, uint32_t authorityEpoch, const PedStateSnapshot& st, uint64_t nowMs, uint16_t& outDirtyMask) {
    uint32_t nid = PedNetId(st.entityId);
    auto it = entities_.find(nid);
    if (it == entities_.end()) {
        ++metrics_.rejectedStaleUpdates;
        return false;
    }
    auto& e = it->second;
    if (e.ownerPlayerId != senderId || e.authorityEpoch != authorityEpoch) {
        ++metrics_.rejectedStaleUpdates;
        return false;
    }
    PedStateSnapshot merged = st;
    merged.ownerPlayerId = e.ownerPlayerId;
    merged.authorityEpoch = e.authorityEpoch;
    outDirtyMask = ComputePedDirtyMask(e.ped, merged);
    e.ped = merged;
    e.lastOwnerPacketMs = nowMs;
    if (outDirtyMask != NSG_NONE) {
        ++e.stateVersion;
        e.lastSyncMs = nowMs;
        grid_.Upsert(nid, e.ped.position);
        for (auto& [cid, baselines] : clientBaselines_) {
            if (cid == senderId) continue;
            auto bit = baselines.find(nid);
            if (bit != baselines.end()) bit->second.pendingDirtyMask |= outDirtyMask;
        }
    }
    return true;
}

bool ReplicationWorld::ApplyObjectUpdate(uint16_t senderId, uint32_t authorityEpoch, const ObjectStateSnapshot& st, uint64_t nowMs, uint16_t& outDirtyMask) {
    uint32_t nid = ObjectNetId(st.entityId);
    auto it = entities_.find(nid);
    if (it == entities_.end()) {
        ++metrics_.rejectedStaleUpdates;
        return false;
    }
    auto& e = it->second;
    if (e.ownerPlayerId != senderId || e.authorityEpoch != authorityEpoch) {
        ++metrics_.rejectedStaleUpdates;
        return false;
    }
    ObjectStateSnapshot merged = st;
    merged.ownerPlayerId = e.ownerPlayerId;
    merged.authorityEpoch = e.authorityEpoch;
    outDirtyMask = ComputeObjectDirtyMask(e.object, merged);
    e.object = merged;
    e.lastOwnerPacketMs = nowMs;
    if (outDirtyMask != OSG_NONE) {
        ++e.stateVersion;
        e.lastSyncMs = nowMs;
        grid_.Upsert(nid, e.object.position);
        for (auto& [cid, baselines] : clientBaselines_) {
            if (cid == senderId) continue;
            auto bit = baselines.find(nid);
            if (bit != baselines.end()) bit->second.pendingDirtyMask |= outDirtyMask;
        }
    }
    return true;
}

bool ReplicationWorld::TransferAuthority(uint32_t netId, uint16_t newOwnerId, uint64_t nowMs) {
    auto it = entities_.find(netId);
    if (it == entities_.end()) return false;
    auto& e = it->second;
    if (e.ownerPlayerId == newOwnerId) return false;
    e.ownerPlayerId = newOwnerId;
    ++e.authorityEpoch;
    ++e.stateVersion;
    e.lastOwnerPacketMs = nowMs;
    e.lastSyncMs = nowMs;
    ++metrics_.migrationsCount;

    uint16_t ownerMask = 0;
    if (e.type == NetEntityType::Vehicle) {
        e.vehicle.ownerPlayerId = newOwnerId;
        if (newOwnerId == INVALID_PLAYER_ID) {
            e.vehicle.velocity = {};
            e.vehicle.angularVelocity = {};
            e.vehicle.throttle = 0.0f;
            e.vehicle.brake = 0.0f;
            ownerMask = VSG_OWNERSHIP | VSG_LIN_VEL | VSG_ANG_VEL | VSG_CONTROLS;
        } else {
            ownerMask = VSG_OWNERSHIP;
        }
    } else if (e.type == NetEntityType::Ped) {
        e.ped.ownerPlayerId = newOwnerId;
        e.ped.authorityEpoch = e.authorityEpoch;
        ownerMask = NSG_OWNERSHIP;
    } else if (e.type == NetEntityType::Object) {
        e.object.ownerPlayerId = newOwnerId;
        e.object.authorityEpoch = e.authorityEpoch;
        ownerMask = OSG_STATE;
    }
    for (auto& [cid, baselines] : clientBaselines_) {
        auto bit = baselines.find(netId);
        if (bit != baselines.end()) bit->second.pendingDirtyMask |= ownerMask;
    }
    return true;
}

bool ReplicationWorld::SetEntityRoutingBucket(uint32_t netId, uint32_t bucket) {
    auto it = entities_.find(netId);
    if (it == entities_.end()) return false;
    it->second.routingBucket = bucket;
    return true;
}

uint32_t ReplicationWorld::GetEntityRoutingBucket(uint32_t netId) const {
    auto it = entities_.find(netId);
    return (it != entities_.end()) ? it->second.routingBucket : 0;
}

bool ReplicationWorld::IsEntityRelevantToClient(uint16_t clientId, uint32_t netId) const {
    const NetEntity* obs = Find(PlayerNetId(clientId));
    const NetEntity* e = Find(netId);
    if (!obs || !e || e->routingBucket != obs->routingBucket) return false;
    auto cit = clientBaselines_.find(clientId);
    if (cit != clientBaselines_.end() && cit->second.count(netId) > 0) return true;
    const float r = StreamInDist(e->type);
    return (e->Position() - obs->Position()).LengthSq() <= r * r;
}

uint16_t ReplicationWorld::FindBestOwner(const NetEntity& e, uint16_t excludePlayerId) const {
    const Vec3 pos = e.Position();
    const float maxRangeSq = StreamInDist(e.type) * StreamInDist(e.type);
    uint16_t bestId = INVALID_PLAYER_ID;
    float bestScore = std::numeric_limits<float>::max();

    for (const auto& [nid, candidate] : entities_) {
        if (candidate.type != NetEntityType::Player) continue;
        if (candidate.routingBucket != e.routingBucket) continue;
        uint16_t pid = candidate.player.playerId;
        if (pid == excludePlayerId) continue;
        float d2 = (candidate.player.position - pos).LengthSq();
        if (d2 > maxRangeSq) continue;
        // Hysteresis stickiness for current owner to avoid boundary ping-pong
        if (pid == e.ownerPlayerId) d2 *= 0.5f;
        if (d2 < bestScore || (d2 == bestScore && pid < bestId)) {
            bestScore = d2;
            bestId = pid;
        }
    }
    return bestId;
}

std::vector<uint32_t> ReplicationWorld::HandlePlayerDisconnect(uint16_t playerId, uint64_t nowMs) {
    std::vector<uint32_t> migrated;
    RemoveClient(playerId);
    RemoveEntity(PlayerNetId(playerId));

    for (auto& [nid, e] : entities_) {
        if (e.type == NetEntityType::Player) continue;
        if (e.ownerPlayerId == playerId) {
            if (e.type == NetEntityType::Vehicle && e.vehicle.driverPlayerId == playerId) {
                e.vehicle.driverPlayerId = INVALID_PLAYER_ID;
            }
            uint16_t nextOwner = FindBestOwner(e, playerId);
            TransferAuthority(nid, nextOwner, nowMs);
            migrated.push_back(nid);
        }
    }
    return migrated;
}

std::vector<uint32_t> ReplicationWorld::RebalanceAuthority(uint64_t nowMs) {
    std::vector<uint32_t> migrated;
    for (auto& [nid, e] : entities_) {
        if (e.type == NetEntityType::Player) continue;
        if (e.type == NetEntityType::Vehicle && e.vehicle.driverPlayerId != INVALID_PLAYER_ID) {
            if (e.ownerPlayerId != e.vehicle.driverPlayerId) {
                TransferAuthority(nid, e.vehicle.driverPlayerId, nowMs);
                migrated.push_back(nid);
            }
            continue;
        }
        bool ownerMissing = (e.ownerPlayerId == INVALID_PLAYER_ID);
        bool ownerTimedOut = (!ownerMissing && (nowMs - e.lastOwnerPacketMs > cfg_.ownerTimeoutMs));
        bool ownerOutOfRange = false;
        if (!ownerMissing) {
            const NetEntity* ownerEnt = Find(PlayerNetId(e.ownerPlayerId));
            if (!ownerEnt) {
                ownerOutOfRange = true;
            } else {
                float outDist = StreamOutDist(e.type);
                if ((ownerEnt->player.position - e.Position()).LengthSq() > outDist * outDist) {
                    ownerOutOfRange = true;
                }
            }
        }
        if (ownerMissing || ownerTimedOut || ownerOutOfRange) {
            uint16_t nextOwner = FindBestOwner(e, ownerTimedOut ? e.ownerPlayerId : INVALID_PLAYER_ID);
            if (nextOwner != e.ownerPlayerId) {
                TransferAuthority(nid, nextOwner, nowMs);
                migrated.push_back(nid);
            }
        }
    }
    return migrated;
}

void ReplicationWorld::AddClient(uint16_t clientId) {
    clientBaselines_[clientId];
}

void ReplicationWorld::RemoveClient(uint16_t clientId) {
    clientBaselines_.erase(clientId);
    admissions_.erase(clientId);
}

void ReplicationWorld::AckClientBaseline(uint16_t clientId, uint32_t netId, uint32_t ackedVersion) {
    auto cit = clientBaselines_.find(clientId);
    if (cit == clientBaselines_.end()) return;
    auto bit = cit->second.find(netId);
    if (bit == cit->second.end()) return;
    if (ackedVersion > bit->second.lastAckedVersion) {
        bit->second.lastAckedVersion = ackedVersion;
    }
}

void ReplicationWorld::RequestFullBaseline(uint16_t clientId, uint32_t netId) {
    auto cit = clientBaselines_.find(clientId);
    if (cit == clientBaselines_.end()) return;
    auto bit = cit->second.find(netId);
    if (bit == cit->second.end()) return;
    const NetEntity* e = Find(netId);
    if (!e) return;
    switch (e->type) {
        case NetEntityType::Player:  bit->second.pendingDirtyMask = PSG_ALL; break;
        case NetEntityType::Vehicle: bit->second.pendingDirtyMask = VSG_ALL; break;
        case NetEntityType::Ped:     bit->second.pendingDirtyMask = NSG_ALL; break;
        case NetEntityType::Object:  bit->second.pendingDirtyMask = OSG_ALL; break;
    }
}

float ReplicationWorld::StreamInDist(NetEntityType t) const {
    switch (t) {
        case NetEntityType::Player:  return cfg_.playerStreamInDist;
        case NetEntityType::Vehicle: return cfg_.vehicleStreamInDist;
        case NetEntityType::Ped:     return cfg_.pedStreamInDist;
        case NetEntityType::Object:  return cfg_.objectStreamInDist;
    }
    return 200.0f;
}

float ReplicationWorld::StreamOutDist(NetEntityType t) const {
    switch (t) {
        case NetEntityType::Player:  return cfg_.playerStreamOutDist;
        case NetEntityType::Vehicle: return cfg_.vehicleStreamOutDist;
        case NetEntityType::Ped:     return cfg_.pedStreamOutDist;
        case NetEntityType::Object:  return cfg_.objectStreamOutDist;
    }
    return 240.0f;
}

uint32_t ReplicationWorld::DesiredIntervalMs(const NetEntity& e, float distSq) const {
    if (e.IsHighPriority() || distSq <= 45.0f * 45.0f) return cfg_.closeIntervalMs;
    if (distSq <= 150.0f * 150.0f) return cfg_.midIntervalMs;
    return cfg_.farIntervalMs;
}

void ReplicationWorld::BuildClientSync(uint16_t clientId, uint64_t nowMs, SyncOutput& out) {
    out.reliableCreates.clear();
    out.reliableRemoves.clear();
    out.deltaRecords.clear();

    const NetEntity* observer = Find(PlayerNetId(clientId));
    if (!observer) return;
    auto cit = clientBaselines_.find(clientId);
    if (cit == clientBaselines_.end()) return;
    auto& baselines = cit->second;
    const Vec3 obsPos = observer->player.position;

    auto t0 = std::chrono::steady_clock::now();

    // 1. Check currently streamed entities for stream-out (with hysteresis radius) or removal
    for (auto it = baselines.begin(); it != baselines.end();) {
        const NetEntity* e = Find(it->first);
        if (!e || e->routingBucket != observer->routingBucket) {
            ByteWriter rw(8);
            rw.WriteU32(it->first);
            out.reliableRemoves.push_back(rw.Data());
            ++metrics_.cloneRemovesSent;
            it = baselines.erase(it);
            continue;
        }
        float outDist = StreamOutDist(e->type);
        if ((e->Position() - obsPos).LengthSq() > outDist * outDist) {
            ByteWriter rw(8);
            rw.WriteU32(it->first);
            out.reliableRemoves.push_back(rw.Data());
            ++metrics_.cloneRemovesSent;
            it = baselines.erase(it);
            continue;
        }
        ++it;
    }

    // 2. Spatial query for entities within maximum stream-in radius
    const float maxRadius = std::max({cfg_.playerStreamInDist, cfg_.vehicleStreamInDist,
                                      cfg_.pedStreamInDist, cfg_.objectStreamInDist});
    grid_.QueryRadius(obsPos, maxRadius, queryScratch_);

    // Spread initial model and ped creation over time for each observer.
    auto& budget = admissions_[clientId];
    if (nowMs >= budget.nextRefill) {
        budget.remaining = 4;
        budget.nextRefill = nowMs + 100;
    }
    admissionCandidates_.clear();
    if (budget.remaining) {
        for (auto nid : queryScratch_) {
            if (baselines.count(nid) || nid == observer->netId) continue;
            auto* e = Find(nid);
            if (!e || e->routingBucket != observer->routingBucket) continue;
            float distance = (e->Position()-obsPos).LengthSq();
            float radius = StreamInDist(e->type);
            if (distance <= radius*radius) admissionCandidates_.emplace_back(distance,nid);
        }
        if (admissionCandidates_.size() > budget.remaining) {
            auto cutoff = admissionCandidates_.begin() + budget.remaining;
            std::nth_element(admissionCandidates_.begin(),cutoff,admissionCandidates_.end());
            admissionCandidates_.resize(budget.remaining);
        }
    }

    for (uint32_t nid : queryScratch_) {
        const NetEntity* e = Find(nid);
        if (!e) continue;
        if (e->routingBucket != observer->routingBucket) continue;
        if (e->type == NetEntityType::Player && e->player.playerId == clientId) continue;

        const float d2 = (e->Position() - obsPos).LengthSq();
        auto bit = baselines.find(nid);
        if (bit == baselines.end()) {
            const float inDist = StreamInDist(e->type);
            if (d2 > inDist * inDist) continue;
            if (!budget.remaining || std::find(admissionCandidates_.begin(), admissionCandidates_.end(),
                    std::make_pair(d2,nid)) == admissionCandidates_.end()) continue;
            --budget.remaining;
            // Stream-in: emit reliable CloneCreate with full state
            ClientEntityBaseline b{};
            b.netId = nid;
            b.createdOnClient = true;
            b.lastSentVersion = e->stateVersion;
            b.lastAckedVersion = e->stateVersion;
            b.lastSentMs = nowMs;
            b.lastFullSyncMs = nowMs;
            b.pendingDirtyMask = 0;
            baselines[nid] = b;

            ByteWriter cw(128);
            switch (e->type) {
                case NetEntityType::Player:  WritePlayerDelta(cw, nid, e->stateVersion, e->authorityEpoch, PSG_ALL, e->player); break;
                case NetEntityType::Vehicle: WriteVehicleDelta(cw, nid, e->stateVersion, e->authorityEpoch, VSG_ALL, e->vehicle); break;
                case NetEntityType::Ped:     WritePedDelta(cw, nid, e->stateVersion, e->authorityEpoch, NSG_ALL, e->ped); break;
                case NetEntityType::Object:  WriteObjectDelta(cw, nid, e->stateVersion, e->authorityEpoch, OSG_ALL, e->object); break;
            }
            out.reliableCreates.push_back(cw.Data());
            ++metrics_.cloneCreatesSent;
            continue;
        }

        // Skip sending own simulated non-player entity back to its owner unless authority just changed
        if (e->ownerPlayerId == clientId && (bit->second.pendingDirtyMask & (e->type == NetEntityType::Vehicle ? VSG_OWNERSHIP : 0)) == 0) {
            bit->second.pendingDirtyMask = 0;
            continue;
        }

        auto& base = bit->second;
        const uint32_t intervalMs = DesiredIntervalMs(*e, d2);
        if (nowMs - base.lastSentMs < intervalMs) continue;

        uint16_t mask = base.pendingDirtyMask;
        // Periodic reconciliation if client has not acked or reconcile timer elapsed
        if ((nowMs - base.lastFullSyncMs >= cfg_.reconcileMs && base.lastAckedVersion < e->stateVersion) ||
            (mask == 0 && nowMs - base.lastFullSyncMs >= cfg_.reconcileMs * 2)) {
            switch (e->type) {
                case NetEntityType::Player:  mask = PSG_ALL; break;
                case NetEntityType::Vehicle: mask = VSG_ALL; break;
                case NetEntityType::Ped:     mask = NSG_ALL; break;
                case NetEntityType::Object:  mask = OSG_ALL; break;
            }
            base.lastFullSyncMs = nowMs;
        }
        if (mask == 0) continue;

        ByteWriter dw(96);
        size_t fullEquiv = 0;
        switch (e->type) {
            case NetEntityType::Player:
                WritePlayerDelta(dw, nid, e->stateVersion, e->authorityEpoch, mask, e->player);
                fullEquiv = 92;
                break;
            case NetEntityType::Vehicle:
                WriteVehicleDelta(dw, nid, e->stateVersion, e->authorityEpoch, mask, e->vehicle);
                fullEquiv = 118;
                break;
            case NetEntityType::Ped:
                WritePedDelta(dw, nid, e->stateVersion, e->authorityEpoch, mask, e->ped);
                fullEquiv = 64;
                break;
            case NetEntityType::Object:
                WriteObjectDelta(dw, nid, e->stateVersion, e->authorityEpoch, mask, e->object);
                fullEquiv = 72;
                break;
        }

        base.lastSentMs = nowMs;
        base.lastSentVersion = e->stateVersion;
        base.pendingDirtyMask = 0;
        metrics_.deltaBytesSent += dw.Data().size();
        metrics_.fullEquivalentBytes += fullEquiv;
        ++metrics_.deltaPacketsSent;
        out.deltaRecords.push_back(dw.Data());
    }

    auto t1 = std::chrono::steady_clock::now();
    metrics_.lastTickCpuUs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
}

const NetEntity* ReplicationWorld::Find(uint32_t netId) const {
    auto it = entities_.find(netId);
    return (it == entities_.end()) ? nullptr : &it->second;
}

NetEntity* ReplicationWorld::FindMutable(uint32_t netId) {
    auto it = entities_.find(netId);
    return (it == entities_.end()) ? nullptr : &it->second;
}

size_t ReplicationWorld::ClientRelevanceCount(uint16_t clientId) const {
    auto it = clientBaselines_.find(clientId);
    return (it == clientBaselines_.end()) ? 0 : it->second.size();
}

} // namespace fourm
