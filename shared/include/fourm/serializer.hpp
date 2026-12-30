#pragma once

#include "common.hpp"
#include "protocol.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace fourm {

class ByteWriter {
public:
    explicit ByteWriter(size_t reserveBytes = 128) { buf_.reserve(reserveBytes); }

    void WriteU8(uint8_t v) { buf_.push_back(v); }
    void WriteI8(int8_t v) { buf_.push_back(static_cast<uint8_t>(v)); }

    void WriteU16(uint16_t v) { WriteRaw(&v, sizeof(v)); }
    void WriteI16(int16_t v) { WriteRaw(&v, sizeof(v)); }
    void WriteU32(uint32_t v) { WriteRaw(&v, sizeof(v)); }
    void WriteI32(int32_t v) { WriteRaw(&v, sizeof(v)); }
    void WriteF32(float v) { WriteRaw(&v, sizeof(v)); }

    void WriteVec3(const Vec3& v) {
        WriteF32(v.x);
        WriteF32(v.y);
        WriteF32(v.z);
    }

    void WriteVec3Fixed16(const Vec3& v, float scale) {
        auto qaxis = [&](float val) -> int16_t {
            if (!std::isfinite(val) || scale <= 0.0f) return 0;
            float scaled = std::clamp(val / scale, -32767.0f, 32767.0f);
            return static_cast<int16_t>(std::lround(scaled));
        };
        WriteI16(qaxis(v.x));
        WriteI16(qaxis(v.y));
        WriteI16(qaxis(v.z));
    }

    // 24-bit signed fixed-point per axis (9 bytes total): 1mm precision across +-8388m
    void WriteVec3Fixed24(const Vec3& v, float scale = 0.001f) {
        auto q24 = [&](float val) {
            int32_t iv = 0;
            if (std::isfinite(val) && scale > 0.0f) {
                iv = static_cast<int32_t>(std::lround(std::clamp(val / scale, -8388607.0f, 8388607.0f)));
            }
            uint32_t u = static_cast<uint32_t>(iv);
            WriteU8(static_cast<uint8_t>(u & 0xFFu));
            WriteU8(static_cast<uint8_t>((u >> 8) & 0xFFu));
            WriteU8(static_cast<uint8_t>((u >> 16) & 0xFFu));
        };
        q24(v.x);
        q24(v.y);
        q24(v.z);
    }

    void WriteQuat(const Quat& q) {
        WriteF32(q.x);
        WriteF32(q.y);
        WriteF32(q.z);
        WriteF32(q.w);
    }

    // Smallest-Three 32-bit Quaternion Compression (2-bit max index + 3x10-bit signed [-511..511])
    void WriteQuatCompressed(const Quat& in) {
        Quat q = in.Normalized();
        float c[4] = {q.x, q.y, q.z, q.w};
        uint32_t maxIdx = 0;
        float maxAbs = std::abs(c[0]);
        for (uint32_t i = 1; i < 4; ++i) {
            float a = std::abs(c[i]);
            if (a > maxAbs) { maxAbs = a; maxIdx = i; }
        }
        if (c[maxIdx] < 0.0f) {
            for (float& v : c) v = -v;
        }
        constexpr float invMax = 511.0f / 0.70710678f;
        uint32_t packed = (maxIdx & 3u) << 30;
        uint32_t shift = 20;
        for (uint32_t i = 0; i < 4; ++i) {
            if (i == maxIdx) continue;
            int32_t qi = static_cast<int32_t>(std::lround(std::clamp(c[i] * invMax, -511.0f, 511.0f)));
            packed |= (static_cast<uint32_t>(qi + 511) & 0x3FFu) << shift;
            shift -= 10;
        }
        WriteU32(packed);
    }

    bool WriteString(const std::string& s, size_t maxLen = 512) {
        if (s.size() > maxLen || s.size() > 0xFFFF) return false;
        WriteU16(static_cast<uint16_t>(s.size()));
        if (!s.empty()) WriteRaw(s.data(), s.size());
        return true;
    }

    void WritePlayerState(const PlayerStateSnapshot& st) {
        WriteU16(st.playerId);
        WriteU32(st.timestampMs);
        WriteVec3(st.position);
        WriteVec3(st.velocity);
        WriteVec3(st.aimTarget);
        WriteF32(st.heading);
        WriteF32(st.health);
        WriteF32(st.armor);
        WriteU32(st.modelHash);
        WriteU32(st.weaponHash);
        WriteU32(st.weaponAmmo);
        WriteU32(st.vehicleId);
        WriteI8(st.seatIndex);
        WriteU16(st.moveFlags);
        WriteU32(st.animGroupHash);
        WriteU32(st.animNameHash);
        if (st.animNameHash || st.clipAmmo != 0xffff) {
            WriteU32(0x314d5046); // FPM1 optional player metadata
            WriteU16(st.animPhase);
            WriteU16(st.clipAmmo);
            if (!st.scriptAnim.empty() && ValidAnimLabel(st.scriptGroup) && ValidAnimLabel(st.scriptAnim)) {
                WriteU32(0x314d4e41); // ANM1 script animation identifiers + blending/speed/flags metadata
                WriteString(st.scriptGroup, 63);
                WriteString(st.scriptAnim, 63);
                WriteU16(st.animFlags);
                WriteU8(static_cast<uint8_t>(std::lround(std::clamp(st.animBlendIn, 0.0f, 25.5f) * 10.0f)));
                WriteU8(static_cast<uint8_t>(std::lround(std::clamp(st.animSpeed, 0.0f, 25.5f) * 10.0f)));
                WriteU16(static_cast<uint16_t>(std::lround(std::clamp(st.animStartPhase, 0.0f, 1.0f) * 65535.0f)));
            }
        }
        if (st.extraFlags != PEF_NONE || st.appearance.hash != 0) {
            WriteU32(0x31525041); // APR1 minute ped flags & clothing/prop appearance
            WriteU8(st.extraFlags);
            WriteU32(st.appearance.hash);
            if (st.appearance.hash != 0) {
                for (int c = 0; c < 11; ++c) { WriteU8(st.appearance.drawable[c]); WriteU8(st.appearance.texture[c]); }
                for (int p = 0; p < 3; ++p) { WriteI8(st.appearance.propIndex[p]); WriteU8(st.appearance.propTex[p]); }
            }
        }
    }

    void WriteVehicleState(const VehicleStateSnapshot& st) {
        WriteU32(st.entityId);
        WriteU32(st.modelHash);
        WriteU16(st.ownerPlayerId);
        WriteU16(st.driverPlayerId);
        WriteU32(st.timestampMs);
        WriteVec3(st.position);
        WriteVec3(st.rotation);
        WriteQuat(st.quaternion);
        WriteVec3(st.velocity);
        WriteVec3(st.angularVelocity);
        WriteF32(st.health);
        WriteF32(st.engineHealth);
        WriteF32(st.steeringAngle);
        WriteF32(st.throttle);
        WriteF32(st.brake);
        WriteU8(st.colorPrimary);
        WriteU8(st.colorSecondary);
        WriteU8(st.colorExtra1);
        WriteU8(st.colorExtra2);
        WriteU8(st.doorOpenMask);
        WriteU8(st.doorDamagedMask);
        WriteU8(st.tyreBurstMask);
        WriteU8(st.lockStatus);
        WriteU16(st.flags);
        bool hasDoorAngle = false;
        for (int d = 0; d < 6; ++d) {
            if (st.doorAngle[d] != 0) { hasDoorAngle = true; break; }
        }
        if (hasDoorAngle) {
            WriteU32(0x31524456); // VDR1 continuous vehicle door angle ratios
            for (int d = 0; d < 6; ++d) WriteU8(st.doorAngle[d]);
        }
        if (st.windowBrokenMask || st.extrasMask || st.livery || st.dirtLevel || st.radioStation != 255) {
            WriteU32(0x31584556); // VEX1 windows, extras, livery, dirt, radio
            WriteU8(st.windowBrokenMask);
            WriteU16(st.extrasMask);
            WriteU8(st.livery);
            WriteU8(st.dirtLevel);
            WriteU8(st.radioStation);
        }
    }

    const std::vector<uint8_t>& Data() const { return buf_; }
    std::vector<uint8_t>& MutableData() { return buf_; }

private:
    void WriteRaw(const void* ptr, size_t len) {
        const auto* p = static_cast<const uint8_t*>(ptr);
        buf_.insert(buf_.end(), p, p + len);
    }
    std::vector<uint8_t> buf_;
};

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t len) : data_(data), len_(len), pos_(0), ok_(true) {}

    bool Ok() const { return ok_; }
    size_t Remaining() const { return (pos_ <= len_) ? (len_ - pos_) : 0; }

    uint8_t ReadU8() {
        uint8_t v = 0;
        ReadRaw(&v, sizeof(v));
        return v;
    }

    int8_t ReadI8() {
        int8_t v = 0;
        ReadRaw(&v, sizeof(v));
        return v;
    }

    uint16_t ReadU16() {
        uint16_t v = 0;
        ReadRaw(&v, sizeof(v));
        return v;
    }

    int16_t ReadI16() {
        int16_t v = 0;
        ReadRaw(&v, sizeof(v));
        return v;
    }

    uint32_t ReadU32() {
        uint32_t v = 0;
        ReadRaw(&v, sizeof(v));
        return v;
    }

    int32_t ReadI32() {
        int32_t v = 0;
        ReadRaw(&v, sizeof(v));
        return v;
    }

    float ReadF32() {
        float v = 0.0f;
        ReadRaw(&v, sizeof(v));
        return v;
    }

    Vec3 ReadVec3() {
        Vec3 v;
        v.x = ReadF32();
        v.y = ReadF32();
        v.z = ReadF32();
        return v;
    }

    Vec3 ReadVec3Fixed16(float scale) {
        return {
            static_cast<float>(ReadI16()) * scale,
            static_cast<float>(ReadI16()) * scale,
            static_cast<float>(ReadI16()) * scale
        };
    }

    Vec3 ReadVec3Fixed24(float scale = 0.001f) {
        auto r24 = [&]() -> float {
            uint32_t b0 = ReadU8();
            uint32_t b1 = ReadU8();
            uint32_t b2 = ReadU8();
            uint32_t u = b0 | (b1 << 8) | (b2 << 16);
            if (u & 0x00800000u) u |= 0xFF000000u;
            int32_t iv = static_cast<int32_t>(u);
            return static_cast<float>(iv) * scale;
        };
        float x = r24(), y = r24(), z = r24();
        return {x, y, z};
    }

    Quat ReadQuat() {
        Quat q;
        q.x = ReadF32();
        q.y = ReadF32();
        q.z = ReadF32();
        q.w = ReadF32();
        return q;
    }

    Quat ReadQuatCompressed() {
        uint32_t packed = ReadU32();
        uint32_t maxIdx = (packed >> 30) & 3u;
        constexpr float scale = 0.70710678f / 511.0f;
        float c[4] = {};
        uint32_t shift = 20;
        float sumSq = 0.0f;
        for (uint32_t i = 0; i < 4; ++i) {
            if (i == maxIdx) continue;
            int32_t qval = static_cast<int32_t>((packed >> shift) & 0x3FFu) - 511;
            c[i] = static_cast<float>(qval) * scale;
            sumSq += c[i] * c[i];
            shift -= 10;
        }
        c[maxIdx] = std::sqrt(std::max(0.0f, 1.0f - sumSq));
        return Quat{c[0], c[1], c[2], c[3]}.Normalized();
    }

    std::string ReadString(size_t maxLen = 512) {
        uint16_t slen = ReadU16();
        if (!ok_ || slen > maxLen || slen > Remaining()) {
            ok_ = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(data_ + pos_), slen);
        pos_ += slen;
        return s;
    }

    PlayerStateSnapshot ReadPlayerState() {
        PlayerStateSnapshot st;
        st.playerId = ReadU16();
        st.timestampMs = ReadU32();
        st.position = ReadVec3();
        st.velocity = ReadVec3();
        st.aimTarget = ReadVec3();
        st.heading = ReadF32();
        st.health = ReadF32();
        st.armor = ReadF32();
        st.modelHash = ReadU32();
        st.weaponHash = ReadU32();
        st.weaponAmmo = ReadU32();
        st.vehicleId = ReadU32();
        st.seatIndex = ReadI8();
        st.moveFlags = ReadU16();
        st.animGroupHash = ReadU32();
        st.animNameHash = ReadU32();
        if (Remaining() >= 8) {
            uint32_t marker = 0;
            std::memcpy(&marker, data_+pos_, 4);
            if (marker == 0x314d5046) {
                ReadU32();
                st.animPhase = ReadU16();
                st.clipAmmo = ReadU16();
                if (Remaining() >= 4) {
                    std::memcpy(&marker, data_+pos_, 4);
                    if (marker == 0x314d4e41) {
                        ReadU32();
                        st.scriptGroup = ReadString(63);
                        st.scriptAnim = ReadString(63);
                        if (!ValidAnimLabel(st.scriptGroup) || !ValidAnimLabel(st.scriptAnim)) ok_ = false;
                        if (ok_ && Remaining() >= 6) {
                            uint32_t nextMarker = 0;
                            if (Remaining() >= 4) std::memcpy(&nextMarker, data_ + pos_, 4);
                            if (nextMarker != 0x31525041) {
                                st.animFlags = ReadU16();
                                st.animBlendIn = static_cast<float>(ReadU8()) * 0.1f;
                                st.animSpeed = static_cast<float>(ReadU8()) * 0.1f;
                                st.animStartPhase = static_cast<float>(ReadU16()) / 65535.0f;
                            }
                        }
                    }
                }
            }
        }
        if (ok_ && Remaining() >= 9) {
            uint32_t marker = 0;
            std::memcpy(&marker, data_ + pos_, 4);
            if (marker == 0x31525041) {
                ReadU32();
                st.extraFlags = ReadU8();
                st.appearance.hash = ReadU32();
                if (st.appearance.hash != 0) {
                    for (int c = 0; c < 11; ++c) { st.appearance.drawable[c] = ReadU8(); st.appearance.texture[c] = ReadU8(); }
                    for (int p = 0; p < 3; ++p) { st.appearance.propIndex[p] = ReadI8(); st.appearance.propTex[p] = ReadU8(); }
                }
            }
        }
        return st;
    }

    VehicleStateSnapshot ReadVehicleState() {
        VehicleStateSnapshot st;
        st.entityId = ReadU32();
        st.modelHash = ReadU32();
        st.ownerPlayerId = ReadU16();
        st.driverPlayerId = ReadU16();
        st.timestampMs = ReadU32();
        st.position = ReadVec3();
        st.rotation = ReadVec3();
        st.quaternion = ReadQuat();
        st.velocity = ReadVec3();
        st.angularVelocity = ReadVec3();
        st.health = ReadF32();
        st.engineHealth = ReadF32();
        st.steeringAngle = ReadF32();
        st.throttle = ReadF32();
        st.brake = ReadF32();
        st.colorPrimary = ReadU8();
        st.colorSecondary = ReadU8();
        st.colorExtra1 = ReadU8();
        st.colorExtra2 = ReadU8();
        st.doorOpenMask = ReadU8();
        st.doorDamagedMask = ReadU8();
        st.tyreBurstMask = ReadU8();
        st.lockStatus = ReadU8();
        st.flags = ReadU16();
        if (Remaining() >= 10) {
            uint32_t marker = 0;
            std::memcpy(&marker, data_ + pos_, 4);
            if (marker == 0x31524456) {
                ReadU32();
                for (int d = 0; d < 6; ++d) st.doorAngle[d] = ReadU8();
            }
        }
        if (ok_ && Remaining() >= 9) {
            uint32_t marker = 0;
            std::memcpy(&marker, data_ + pos_, 4);
            if (marker == 0x31584556) {
                ReadU32();
                st.windowBrokenMask = ReadU8();
                st.extrasMask = ReadU16();
                st.livery = ReadU8();
                st.dirtLevel = ReadU8();
                if (Remaining() >= 1) st.radioStation = ReadU8();
            }
        }
        return st;
    }

private:
    void ReadRaw(void* dst, size_t len) {
        if (!ok_ || pos_ + len > len_) {
            ok_ = false;
            return;
        }
        std::memcpy(dst, data_ + pos_, len);
        pos_ += len;
    }

    const uint8_t* data_;
    size_t len_;
    size_t pos_;
    bool ok_;
};

// Each record is a full snapshot. Losing a packet needs no baseline repair.
template<class PlayerFn, class VehicleFn>
bool DecodeBatch(const uint8_t* data, size_t length, PlayerFn player, VehicleFn vehicle) {
    if (!length || length > MAX_PACKET_SIZE-sizeof(PacketHeader)) return false;
    while (length) {
        if (length < 2 || size_t(data[1])+2 > length) return false;
        size_t n=data[1];
        ByteReader r(data+2,n);
        if (data[0]==uint8_t(PacketType::PlayerState)) {
            auto st=r.ReadPlayerState();
            if (!r.Ok() || r.Remaining()) return false;
            player(st);
        } else if (data[0]==uint8_t(PacketType::VehicleState)) {
            auto st=r.ReadVehicleState();
            if (!r.Ok() || r.Remaining()) return false;
            vehicle(st);
        } else return false;
        length-=n+2;
        data+=n+2;
    }
    return true;
}

inline std::vector<uint8_t> BuildPacket(PacketType type, uint8_t flags, uint16_t seq, uint16_t ack, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> out(sizeof(PacketHeader) + payload.size());
    PacketHeader hdr;
    hdr.type = static_cast<uint8_t>(type);
    hdr.flags = flags;
    hdr.seq = seq;
    hdr.ack = ack;
    hdr.payloadSize = static_cast<uint16_t>(payload.size());
    std::memcpy(out.data(), &hdr, sizeof(hdr));
    if (!payload.empty()) {
        std::memcpy(out.data() + sizeof(hdr), payload.data(), payload.size());
    }
    return out;
}

} // namespace fourm
