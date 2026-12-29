#pragma once
#include "common.hpp"
#include <algorithm>
#include <deque>
#include <type_traits>

namespace fourm {

// Keep the curve inside the segment on each axis. In particular an abrupt
// stop cannot cause a tangent to pull a stationary player through a wall.
inline float MotionAxis(float a, float b, float va, float vb, float seconds, float t) {
    float d = b - a;
    if (std::abs(d) < 1e-5f || seconds > .25f) return LerpF(a,b,t);
    float m0 = std::clamp(va * seconds / d, 0.f, 2.f);
    float m1 = std::clamp(vb * seconds / d, 0.f, 2.f);
    return a + d * t * (m0 + t * (3 - 2*m0 - m1 + t * (m0 + m1 - 2)));
}

inline Vec3 MotionCurve(Vec3 a, Vec3 b, Vec3 u, Vec3 v, float seconds, float t) {
    return {MotionAxis(a.x,b.x,u.x,v.x,seconds,t), MotionAxis(a.y,b.y,u.y,v.y,seconds,t),
            MotionAxis(a.z,b.z,u.z,v.z,seconds,t)};
}

enum class Phase { Idle, Walk, Run, Sprint, Rising, Apex, Falling, Swim, Ragdoll, Seat, Dead };
inline Phase MovementPhase(const PlayerStateSnapshot& p) {
    auto flags = p.moveFlags;
    if ((flags & PMF_DEAD) || p.health <= 0) return Phase::Dead;
    if (p.vehicleId != INVALID_ENTITY_ID || (flags & PMF_IN_VEHICLE)) return Phase::Seat;
    if (flags & PMF_RAGDOLL) return Phase::Ragdoll;
    if (flags & PMF_SWIMMING) return Phase::Swim;
    if (flags & (PMF_JUMPING | PMF_FALLING)) {
        if (p.velocity.z > .3f) return Phase::Rising;
        return p.velocity.z < -.3f ? Phase::Falling : Phase::Apex;
    }
    if (flags & PMF_SPRINTING) return Phase::Sprint;
    if (flags & PMF_RUNNING) return Phase::Run;
    if (flags & PMF_WALKING) return Phase::Walk;
    return Phase::Idle;
}

inline uint16_t Gait(float speed, uint16_t previous) {
    if (speed > ((previous & PMF_SPRINTING) ? 4.05f : 4.45f)) return PMF_SPRINTING;
    if (speed > ((previous & PMF_RUNNING) ? 1.55f : 1.85f)) return PMF_RUNNING;
    if (speed > ((previous & PMF_WALKING) ? .12f : .25f)) return PMF_WALKING;
    return 0;
}

struct MotionStats {
    float jitterMs = 0, delayMs = 85, ageMs = 0, error = 0;
    uint32_t samples = 0, repeats = 0, reordered = 0, predictions = 0, resets = 0;
};

// An entity has one source clock at a time. Unwrap 32-bit game ticks and
// estimate the offset from the earliest packets, not from each arrival.
template<class State>
class MotionTrack {
    static constexpr bool player = std::is_same_v<State, PlayerStateSnapshot>;
    struct Frame { int64_t time; State state; };
    std::deque<Frame> frames_;
    int64_t offset_ = 0, cursor_ = -1000;
    uint64_t arrival_ = 0, sampleMs_ = 0;
    float interval_ = 40;
    MotionStats stats_;
public:
    const MotionStats& Stats() const { return stats_; }
    void Clear() {
        frames_.clear();
        cursor_ = -1000;
        sampleMs_ = 0;
        interval_ = 40;
        stats_.delayMs = player ? 85.f : 100.f;
        stats_.jitterMs = 0;
        ++stats_.resets;
    }

    bool Push(uint64_t arrival, const State& next) {
        if constexpr (!player) {
            if (!frames_.empty() && frames_.back().state.ownerPlayerId != next.ownerPlayerId) Clear();
        }
        int64_t time = 0;
        if (!frames_.empty()) {
            const auto& last = frames_.back();
            int32_t dt = static_cast<int32_t>(next.timestampMs - last.state.timestampMs);
            if (dt == 0) { ++stats_.repeats; return false; }
            if (dt < 0) { ++stats_.reordered; return false; }
            auto elapsed = static_cast<int64_t>(arrival - arrival_);
            float distance = (next.position - last.state.position).Length();
            float limit = (player ? 5.f : 12.f) + dt * (player ? .03f : .15f);
            bool discontinuity = dt > 800 || elapsed > 800 || distance > limit;
            if constexpr (player)
                discontinuity |= next.vehicleId != last.state.vehicleId ||
                                 ((next.moveFlags ^ last.state.moveFlags) & PMF_DEAD) != 0;
            if (discontinuity) Clear();
            else {
                time = last.time + dt;
                auto observed = static_cast<int64_t>(arrival) - time;
                offset_ = std::min(observed, offset_ + (elapsed > 0 ? 1 : 0));
                if (dt <= 180) {
                    interval_ += .08f * (std::clamp(float(dt), 25.f, 80.f) - interval_);
                    stats_.jitterMs += .1f * (std::min(100.f, std::abs(float(elapsed - dt))) - stats_.jitterMs);
                }
                stats_.error = (next.position - (last.state.position + last.state.velocity * (dt*.001f))).Length();
            }
        }
        if (frames_.empty()) offset_ = static_cast<int64_t>(arrival);
        frames_.push_back({time,next});
        if (frames_.size() > 32) frames_.pop_front();
        arrival_ = arrival;
        ++stats_.samples;
        return true;
    }

    bool Sample(uint64_t now, State& result) {
        if (frames_.empty()) return false;
        float desired = std::clamp(interval_ * (player ? 1.65f : 2.f) + 2.4f*stats_.jitterMs,
                                   player ? 65.f : 80.f, player ? 155.f : 185.f);
        int64_t step = sampleMs_ ? static_cast<int64_t>(now - sampleMs_) : 0;
        stats_.delayMs += std::clamp(desired - stats_.delayMs, -step*.04f, step*.2f);
        int64_t target = static_cast<int64_t>(now) - offset_ - int64_t(stats_.delayMs);
        if (!sampleMs_ || step > 300) cursor_ = target;
        else {
            // Slew toward the desired timeline without reversing or skipping a frame on a jitter spike.
            int64_t maxAdjust = (step + 9) / 10;
            cursor_ += step + std::clamp(target - cursor_ - step, -maxAdjust, maxAdjust);
        }
        sampleMs_ = now;
        stats_.ageMs = float(now - arrival_);
        while (frames_.size() > 1 && frames_[1].time <= cursor_) frames_.pop_front();
        const auto& a = frames_.front();
        result = a.state;
        if (cursor_ <= a.time) return true;
        if (frames_.size() > 1) {
            const auto& b = frames_[1];
            float span = float(b.time - a.time);
            float t = float(cursor_ - a.time) / span;
            if constexpr (player) result = InterpolatePlayerState(a.state,b.state,t);
            else result = InterpolateVehicleState(a.state,b.state,t);
            result.position = MotionCurve(a.state.position,b.state.position,a.state.velocity,b.state.velocity,span*.001f,t);
            return true;
        }
        ++stats_.predictions;
        float lead = float(cursor_ - a.time);
        float cap = player ? 90.f : 135.f;
        float seconds = std::min(lead,cap)*.001f;
        if constexpr (player) {
            result = InterpolatePlayerState(a.state,a.state,1,seconds);
            if ((result.moveFlags & (PMF_FALLING | PMF_JUMPING)) && !(result.moveFlags & PMF_IN_VEHICLE))
                result.position.z -= 4.905f * seconds * seconds;
        } else {
            result = InterpolateVehicleState(a.state,a.state,1,seconds);
            if (!(result.flags & VF_DEAD)) {
                float yaw = std::clamp(result.angularVelocity.z,-180.f,180.f)*seconds;
                result.rotation.z += yaw;
                const auto q = result.quaternion;
                float c = std::cos(yaw*.00872664626f), s = std::sin(yaw*.00872664626f);
                result.quaternion = Quat{c*q.x-s*q.y, c*q.y+s*q.x, c*q.z+s*q.w, c*q.w-s*q.z}.Normalized();
                if (result.flags & VF_IN_AIR) result.position.z -= 4.905f*seconds*seconds;
            }
        }
        if (lead > cap) {
            result.velocity = {};
            if constexpr (player) {
                result.moveFlags &= ~(PMF_WALKING | PMF_RUNNING | PMF_SPRINTING | PMF_FIRING);
                if (lead > 300) {
                    if (result.moveFlags & PMF_MELEE) result.animNameHash = result.animGroupHash = 0;
                    result.moveFlags &= ~(PMF_MELEE | PMF_JUMPING | PMF_FALLING);
                }
            }
            else result.angularVelocity = {};
        }
        return true;
    }
};

// Native speed can be zero or in a different coordinate frame. Compare with
// displacement only across contiguous samples from the same entity.
inline Vec3 CheckedVelocity(Vec3 raw, Vec3 displacement, float dt, float limit) {
    if (!(dt >= .008f && dt <= .22f)) return raw;
    Vec3 measured = displacement * (1.f/dt);
    if (!(measured.LengthSq() <= limit*limit)) return raw;
    if ((raw-measured).LengthSq() > 4.f || (raw.LengthSq() < .01f && measured.LengthSq() > .16f))
        return measured;
    return raw;
}

enum class VehicleKind { Unknown, Road, Bike, Boat, Aircraft };
// Approximate the lateral deflection of a glancing vehicle contact.
inline Vec3 VehicleHitVelocity(Vec3 velocity, Vec3 offset) {
    float speed = std::hypot(velocity.x, velocity.y);
    if (speed < .01f) return {};
    float nx = -velocity.y / speed, ny = velocity.x / speed;
    float side = std::clamp((offset.x * nx + offset.y * ny) / 1.5f, -1.f, 1.f);
    float forward = .55f - .2f * std::abs(side);
    float deflection = std::min(speed * .3f, 5.f) * side;
    return {velocity.x * forward + nx * deflection, velocity.y * forward + ny * deflection,
            std::clamp(speed * .18f + velocity.z * .35f, .35f, 4.f)};
}
struct VehicleCommand {
    Vec3 position;
    float forwardSpeed, blend;
    bool correct, snap;
};

inline VehicleCommand DriveVehicle(const VehicleStateSnapshot& v, VehicleKind kind, Vec3 current, float seconds) {
    const bool airborne = (v.flags & VF_IN_AIR) || kind == VehicleKind::Aircraft;
    const bool marine = kind == VehicleKind::Boat;
    float yaw = v.rotation.z * .01745329252f;
    float forward = -std::sin(yaw)*v.velocity.x + std::cos(yaw)*v.velocity.y;
    Vec3 error = v.position - current;
    float distance = error.Length();
    bool snap = distance > (airborne ? 18.f : 10.f);
    // Vertical suspension/bobbing on land and water belongs to the local engine.
    if (!airborne && !snap && std::abs(error.z) < (marine ? .38f : .10f)) error.z = 0;
    float rate = airborne ? 12.f : marine ? 8.f : kind == VehicleKind::Bike ? 18.f : 14.f;
    float blend = snap ? 1.f : 1.f - std::exp(-rate * std::clamp(seconds, .001f, .08f));
    float extra = std::clamp((-std::sin(yaw)*error.x + std::cos(yaw)*error.y)*2.f,-3.f,3.f);
    if (!snap && !airborne && !marine) {
        error.x += std::sin(yaw)*extra*.25f;
        error.y -= std::cos(yaw)*extra*.25f;
    }
    return {current + error*blend, forward + (snap || airborne || marine ? 0.f : extra), blend,
            error.Length() > (v.velocity.LengthSq() < .04f ? .12f : .055f), snap};
}

struct PedDrive {
    Phase previous = Phase::Idle;
    uint64_t refresh = 0, lastJump = 0;
    Vec3 direction{};
    struct Command {
        bool jump = false, move = false, stop = false, snap = false, airborne = false;
        int mode = 0;
        float playback = 1;
        Vec3 velocity{}, destination{};
    };
    Command Update(const PlayerStateSnapshot& p, Vec3 actual, uint64_t now) {
        Command cmd;
        Phase phase = MovementPhase(p);
        auto air = [](Phase f) { return f == Phase::Rising || f == Phase::Apex || f == Phase::Falling; };
        auto gait = [](Phase f) { return f == Phase::Walk || f == Phase::Run || f == Phase::Sprint; };
        cmd.airborne = air(phase);
        // A lost takeoff packet can leave the apex as the first observed frame.
        bool takeoff = (p.moveFlags & PMF_JUMPING) && !(p.moveFlags & PMF_FALLING);
        cmd.jump = takeoff && !air(previous) && (!lastJump || now-lastJump >= 220);
        if (cmd.jump) lastJump = now;
        Vec3 delta = p.position - actual;
        float error = delta.Length();
        cmd.snap = error > (cmd.airborne ? 8.f : 5.f);
        float speed = std::hypot(p.velocity.x, p.velocity.y);
        bool moving = !cmd.airborne && !cmd.jump && gait(phase) && speed > .08f;
        if (moving) {
            Vec3 dir{p.velocity.x/speed, p.velocity.y/speed, 0};
            bool changed = dir.x*direction.x + dir.y*direction.y < .82f;
            cmd.move = phase != previous || changed || now >= refresh || cmd.snap;
            cmd.mode = phase == Phase::Sprint ? 4 : phase == Phase::Run ? 3 : 2;
            float reference = cmd.mode == 4 ? 5.8f : cmd.mode == 3 ? 3.4f : 1.45f;
            cmd.playback = std::clamp(speed/reference, .78f, 1.32f);
            cmd.destination = p.position + dir * std::max(15.f, speed*5.f);
            if (cmd.move) { direction = dir; refresh = now + 550; }
        }
        cmd.stop = phase == Phase::Idle && gait(previous);
        cmd.velocity = p.velocity;
        if (!cmd.snap && error > .045f) {
            float maxCorrection = cmd.airborne ? 2.5f : moving ? 2.f : 1.2f;
            cmd.velocity = cmd.velocity + delta * std::min(5.f,maxCorrection/error);
        }
        if (!cmd.airborne && phase != Phase::Swim && phase != Phase::Ragdoll)
            cmd.velocity.z = p.velocity.z;
        previous = phase;
        return cmd;
    }
};

// One trigger per observed firing edge or ammunition decrement. A held
// input, menu click or weapon switch alone is never evidence of a shot.
inline bool Fired(const PlayerStateSnapshot& p, const PlayerStateSnapshot& old) {
    if (!p.weaponHash || (p.moveFlags & PMF_DEAD)) return false;
    bool same = p.weaponHash == old.weaponHash;
    bool shooting = (p.moveFlags & PMF_FIRING) != 0;
    return shooting && (!same || !(old.moveFlags & PMF_FIRING) || p.weaponAmmo < old.weaponAmmo);
}

} // namespace fourm
