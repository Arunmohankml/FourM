#pragma once
#include "common.hpp"
namespace fourm {
// Lowercase names from the shipped RP scripts. Network data never supplies native strings.
constexpr uint32_t ClipKey(const char* name) {
    uint32_t h = 0;
    while (*name) { h += uint8_t(*name++); h += h<<10; h ^= h>>6; }
    h += h<<3; h ^= h>>11; return h + (h<<15);
}
struct ScriptClip {
    const char *group, *name;
    float blend;
    uint32_t groupKey = ClipKey(group), nameKey = ClipKey(name);
};
inline constexpr ScriptClip clips[] = {
    {"cop","armsup_loop",8}, {"amb_sit_chair_m","sit_down_front_b",8},
    {"amb@wasted_b","idle_a",8}, {"gestures@mp_male","wave",8},
    {"gestures@mp_male","finger",8}, {"amb@smoking","stand_smoke",8},
    {"amb@dance_femidl_a","loop_a",8}, {"amb@dance_femidl_b","loop_b",8},
    {"amb@dance_femidl_c","loop_c",8}, {"amb@dance_maleidl_a","loop_a",8},
    {"amb@dance_maleidl_b","loop_b",8}, {"amb@dance_maleidl_c","loop_c",8},
    {"amb@dance_maleidl_d","loop_d",8}, {"amb@bouncer_idles_b","lookaround_a",8},
    {"amb@lean_idles","lean_idle_a",8}, {"climb_std","ladder_idle",8},
    {"climb_std","ladder_geton",8}, {"climb_std","ladder_climb_run",8},
    {"climb_std","ladder_climb_down_run",8}, {"amb@default","service_default",8},
    {"amb@rake_idles","stand_idle_c",8}, {"missttkill","piss_loop",8},
    {"mini_golf","putt_limber",8}, {"amb@drill_create","drill_create",8},
    {"gun@aim_idles","handgun",8},
    {"medic","medic_cpr_loop",8}, {"pickup_object","pickup_low",6},
    {"amb@umbrella_open_a","stand_open",9}, {"amb@vendor","stand_eat_fastfood_2",8},
    {"amb@coffee_idle_f","drink_a",8}, {"clothing","brushoff_suit_stand",8},
    {"clothing","reach_low",8}, {"amb@smoking_spliff","create_spliff",8}
};
// Only play an observed strike. The melee mode bit alone also covers blocking.
inline constexpr ScriptClip strikes[] = {
    {"melee_baseball_core","hook_l",8}, {"melee_baseball_core","hook_r",8},
    {"melee_baseball_core","low_kick_r",8}, {"melee_baseball_core","ground_attack_a",8},
    {"melee_knife_core","med_swipe_start_a",8}, {"melee_knife_core","med_swipe_start_b",8},
    {"melee_knife_core","partial_swipe",8}, {"melee_knife_core","low_kick_r",8},
    {"melee_player_unarmed","jab_l",8}, {"melee_player_unarmed","jab_r",8},
    {"melee_player_unarmed","punch_l",8}, {"melee_player_unarmed","punch_r",8},
    {"melee_player_unarmed","straight_l",8}, {"melee_player_unarmed","straight_r",8},
    {"melee_player_unarmed","hook_l",8}, {"melee_player_unarmed","hook_r",8},
    {"melee_player_unarmed","hook_l_long",8}, {"melee_player_unarmed","hook_r_long",8},
    {"melee_player_unarmed","uppercut_l",8}, {"melee_player_unarmed","uppercut_r",8},
    {"melee_player_unarmed","kick_l",8}, {"melee_player_unarmed","kick_r",8},
    {"melee_player_unarmed","low_kick_l",8}, {"melee_player_unarmed","low_kick_r",8},
    {"melee_player_unarmed","low_kick_r_long",8}, {"melee_player_unarmed","roundhouse_l",8},
    {"melee_player_unarmed","roundhouse_r",8}, {"melee_player_unarmed","elbow_l",8},
    {"melee_player_unarmed","elbow_r",8}, {"melee_player_unarmed","knee",8},
    {"melee_player_unarmed","headbutt",8}, {"melee_player_unarmed","lowblow_l",8},
    {"melee_player_unarmed","lowblow_r",8}, {"melee_player_unarmed","counter_l",8},
    {"melee_player_unarmed","counter_r",8}, {"melee_player_unarmed","shove",8},
    {"melee_player_unarmed","ground_kick",8}, {"melee_player_unarmed","ground_attack_a",8}
};
inline bool IsStrike(const PlayerStateSnapshot& p) {
    return p.animNameHash && (p.animGroupHash == ClipKey("melee_player_unarmed") ||
        p.animGroupHash == ClipKey("melee_baseball_core") || p.animGroupHash == ClipKey("melee_knife_core"));
}
inline const ScriptClip* FindClip(const PlayerStateSnapshot& p) {
    if (IsStrike(p)) {
        for (const auto& c : strikes) if (c.groupKey == p.animGroupHash && c.nameKey == p.animNameHash) return &c;
        return nullptr;
    }
    for (auto& c : clips)
        if (c.groupKey == p.animGroupHash && c.nameKey == p.animNameHash) return &c;
    return nullptr;
}

// Retain very short observations through a send interval and a lost datagram.
// Keep the last measured phase. Never infer a punch from a mouse click.
struct ActionCapture {
    uint64_t strikeUntil = 0, jumpUntil = 0, ragdollUntil = 0;
    uint32_t strikeGroup = 0, strikeName = 0, strikeWeapon = 0;
    uint16_t strikePhase = 0;
    bool prevAir = false;
    void Update(PlayerStateSnapshot& p, uint64_t now) {
        if (p.moveFlags & (PMF_DEAD | PMF_SWIMMING | PMF_IN_VEHICLE) || p.health <= 0) {
            *this = {};
            return;
        }
        if (p.moveFlags & PMF_RAGDOLL) ragdollUntil = now + 135;
        if (now < ragdollUntil) {
            p.moveFlags |= PMF_RAGDOLL;
            strikeUntil = jumpUntil = 0;
            prevAir = false;
            return;
        }
        bool rawAir = (p.moveFlags & (PMF_JUMPING | PMF_FALLING)) != 0;
        if ((p.moveFlags & PMF_JUMPING) && !prevAir) jumpUntil = now + 150;
        prevAir = rawAir;
        if (now < jumpUntil && !(p.moveFlags & PMF_FALLING) && !rawAir) p.moveFlags |= PMF_JUMPING;
        if (p.moveFlags & (PMF_JUMPING | PMF_FALLING)) {
            strikeUntil = 0;
            return;
        }
        if (IsStrike(p)) {
            strikeUntil = now + 125;
            strikeName = p.animNameHash;
            strikeGroup = p.animGroupHash;
            strikeWeapon = p.weaponHash;
            strikePhase = p.animPhase;
        } else if (p.animNameHash || p.weaponHash != strikeWeapon) strikeUntil = 0;
        if (now < strikeUntil) {
            p.moveFlags |= PMF_MELEE;
            p.animGroupHash = strikeGroup;
            p.animNameHash = strikeName;
            p.animPhase = strikePhase;
        }
    }
};
}
