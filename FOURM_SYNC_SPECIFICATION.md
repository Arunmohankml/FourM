# FourM — Complete Multiplayer Synchronization Specification

**GTA IV (`1.0.7.0`) · CLIENT / SERVER · GAMEPLAY-FOCUSED · ENGINEERING MASTER CHECKLIST**

> **Core Standard:** If it affects gameplay, player interaction, or what another player sees, hears, drives, shoots, or experiences in the shared world, it belongs here. Cosmetic-only local variables that GTA IV already simulates identically on each client (water wave colour, wind direction, clouds, temperature, foliage sway) are intentionally excluded.

### Status Legend (4 Separate Statuses per Feature)
Each feature tracks four independent verification gates:
- **P (Protocol & Schema):** Wire packet, struct fields, sync-tree bitmask, delta serializer, or event schema.
- **S (Server Authority):** Server tracking, ownership/epoch check, anti-cheat bounds, or relay routing.
- **C (Client Native Sync):** Game-thread capture (`ReadLocal*`) & remote presentation (`UpdateRemote*` / Lua).
- **V (Verified):** Exercised by `fourm_unit_tests`, `sync_lab.mjs`, `replication_lab.mjs`, or live GTA IV sessions.

Markers: `✅` Complete · `🟡` Partial / Subset · `⬜` Not Yet Implemented · `🔌` Script / Resource Driven

---

## Dependency Roadmap

- **Phase 1 — Multiplayer Foundation:** Entity identity & lifecycle, player movement/animation, vehicle physics & occupants, ownership & migration, snapshot interpolation, reliable events, join-in-progress baselines.
- **Phase 2 — Complete Shared World:** Ambient NPCs, traffic, NPC combat/death, vehicle damage, weapons & explosions, weather & server clock, objects & attachments.
- **Phase 3 — Gameplay Completeness:** Police & emergency services, interiors, phone & interactions, missions & scripted events, inventory & character clothing, audio & voice.
- **Phase 4 — Advanced Platform:** Resource isolation, CitizenIV compatibility, custom `.wft`/`.wtd` asset streaming, NUI lifecycle, advanced vehicle classes, server persistence, anti-cheat validation.
- **Phase 5 — Production Quality:** Network simulation testing, stress tests, packet/cadence optimization, crash recovery, reconnection, long-duration stability, automated regression suite.

---

## 1. Player Synchronization

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Player creation and deletion | ✅ | ✅ | ✅ | ✅ | `PlayerJoin`/`PlayerLeave` + `CloneCreate`/`CloneRemove` |
| Player position, rotation and heading | ✅ | ✅ | ✅ | ✅ | `PSG_TRANSFORM`, `NoOffset` coords + heading blend |
| Player velocity and movement direction | ✅ | ✅ | ✅ | ✅ | `PSG_MOVEMENT`, `CheckedVelocity`, `MotionTrack` |
| Walking, running and sprinting | ✅ | ✅ | ✅ | ✅ | `PMF_WALKING/RUNNING/SPRINTING` + `Gait()` + `TASK_GO_STRAIGHT_TO_COORD` |
| Jumping and landing | ✅ | ✅ | ✅ | ✅ | `PMF_JUMPING`, `TASK_JUMP`, standing `jump_on_spot` fallback |
| Falling and freefall | ✅ | ✅ | ✅ | ✅ | `PMF_FALLING`, airborne Z-velocity tracking |
| Swimming and diving | ✅ | ✅ | 🟡 | 🟡 | `PMF_SWIMMING` flag synced; deep dive posture partial |
| Climbing | ✅ | ✅ | ✅ | ✅ | `PEF_CLIMBING` (`IS_PED_CLIMBING`) + `climb_std` clips |
| Crouching and sneaking | ✅ | ✅ | ✅ | 🟡 | `PMF_CROUCHING` -> `SET_CHAR_DUCKING` / `TASK_TOGGLE_DUCK` |
| Taking cover and moving in cover | ✅ | ✅ | 🟡 | ⬜ | `PEF_COVER` (`IS_PED_IN_COVER`); cover aim task partial |
| Strafing and backward movement | ✅ | ✅ | ✅ | ✅ | Velocity vector + `aimWalk` (`0x2A2959DA`) + `DesiredHeading` |
| Player ragdoll and recovery | ✅ | ✅ | ✅ | ✅ | `PMF_RAGDOLL`, `SWITCH_PED_TO_RAGDOLL`, `IS_CHAR_GETTING_UP` |
| Knockback and collision reactions | ✅ | ✅ | ✅ | ✅ | `PlayerDamage` impulse + `applyContact` |
| Player health and armour | ✅ | ✅ | ✅ | ✅ | `PSG_HEALTH`, `SET_CHAR_HEALTH`, `ADD_ARMOUR_TO_CHAR` |
| Player death and respawn | ✅ | ✅ | ✅ | ✅ | `PMF_DEAD`, zero-slowmo `SET_TIME_SCALE(1.0)`, respawn reset |
| Player teleportation | ✅ | ✅ | ✅ | 🟡 | `SetPlayerPosition`, large-delta snap threshold in `PedDrive` |
| Player freeze and unfreeze | 🔌 | 🔌 | 🔌 | ⬜ | Resource native `FreezeCharPosition`; needs `PEF_FROZEN` state |
| Player visibility and collision state | ✅ | ✅ | 🟡 | 🟡 | `PEF_INVISIBLE` -> `SET_CHAR_VISIBLE`; collision toggle planned |
| Player model and clothing | ✅ | ✅ | ✅ | ✅ | `PSG_IDENTITY` + `PlayerAppearance` (11 drawables + 3 props) |
| Player facial and head animations | ⬜ | ⬜ | ⬜ | ⬜ | `TaskPlayAnimFacial` hook planned |
| Player attachment to vehicles and objects | ✅ | ✅ | 🟡 | ✅ | `PSG_VEHICLE_OCC` + `ObjectSyncGroup.attachedToNetId` |
| Player movement interpolation | ✅ | ✅ | ✅ | ✅ | `MotionTrack<PlayerStateSnapshot>` jitter buffer |
| Player state recovery after packet loss | ✅ | ✅ | ✅ | ✅ | `ActionCapture` + `BaselineAck`/`BaselineReq` + `2500ms` reconcile |

---

## 2. Player Animations and Actions

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Idle and movement animations | ✅ | ✅ | ✅ | ✅ | Native locomotion + turn-in-place `TASK_ACHIEVE_HEADING` |
| Animation transitions and blending | ✅ | ✅ | ✅ | ✅ | `TASK_PLAY_ANIM_WITH_FLAGS` + phase alignment |
| Animation playback speed | 🟡 | 🟡 | 🟡 | 🟡 | `SetCharMoveAnimSpeedMultiplier` for locomotion speed |
| Animation interruption | ✅ | ✅ | ✅ | ✅ | Clears `activeClip` & tasks cleanly when clip ends |
| Weapon aiming and firing animations | ✅ | ✅ | ✅ | ✅ | `PMF_AIMING`, `TASK_AIM_GUN_AT_COORD`, `TASK_SHOOT_AT_COORD` |
| Reloading and weapon switching | ✅ | ✅ | ✅ | 🟡 | `PMF_RELOADING`, `WeaponReload` + `gun@*` reload clip |
| Melee attacks, punches and kicks | ✅ | ✅ | ✅ | ✅ | `strikes[]` table + `animPhase` + fallback punches |
| Blocking and dodging | 🟡 | 🟡 | 🟡 | ⬜ | `PMF_MELEE` bit tracked; dedicated block/dodge clips planned |
| Grenade and Molotov throwing | 🟡 | 🟡 | 🟡 | ⬜ | Weapon hash synced; dedicated throw arc event planned |
| Cover animations | 🟡 | 🟡 | 🟡 | ⬜ | `PEF_COVER` replicated; remote `TASK_PUT_CHAR_DIRECTLY_INTO_COVER` pending |
| Phone usage | 🔌 | 🔌 | 🟡 | ⬜ | NUI phone event works; remote holding-phone upper-body clip planned |
| Sitting and standing | ✅ | ✅ | ✅ | ✅ | `amb_sit_chair_m` + arbitrary `ObserveScriptAnimation` |
| Entering and exiting vehicles | ✅ | ✅ | ✅ | ✅ | `PMF_ENTERING_VEH`, `TASK_ENTER_CAR_AS_PASSENGER`, `TASK_LEAVE_CAR` |
| Opening and closing doors | ✅ | ✅ | ✅ | ✅ | `doorOpenMask` + continuous `doorAngle[6]` |
| Picking up and dropping objects | 🔌 | ⬜ | ⬜ | ⬜ | Object carry/drop event planned |
| Carrying objects | 🔌 | ⬜ | ⬜ | ⬜ | Bone attachment replication planned |
| Player gestures and emotes | ✅ | ✅ | ✅ | ✅ | `clips[]` table (dances, wave, smoke, finger) + `ANM1` |
| Synchronized two-player interactions | ⬜ | ⬜ | ⬜ | ⬜ | Paired anim sync event planned |
| Animation state recovery | ✅ | ✅ | ✅ | ✅ | Re-triggers missing loop / clears stuck anims |

---

## 3. Weapons and Combat

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Current weapon and weapon inventory | ✅ | ✅ | 🟡 | ✅ | Active `weaponHash` + 0-ammo firearm persistence |
| Weapon switching | ✅ | ✅ | ✅ | ✅ | `WeaponSwitch` event + `GIVE_WEAPON_TO_CHAR` / `SET_CURRENT_WEAPON` |
| Ammunition and magazine count | ✅ | ✅ | ✅ | ✅ | `weaponAmmo` + `clipAmmo` (`SET_AMMO_IN_CLIP`) |
| Reload state | ✅ | ✅ | ✅ | 🟡 | `PMF_RELOADING` + `WeaponReload` |
| Shooting and firing rate | ✅ | ✅ | ✅ | ✅ | `WeaponFire` (`25ms` server cooldown) |
| Shot origin and direction | ✅ | ✅ | ✅ | ✅ | `muzzle` + `target` vectors |
| Bullet trajectory and impact | ✅ | ✅ | ✅ | 🟡 | `TASK_SHOOT_AT_COORD` from remote shooter |
| Hit registration | ✅ | ✅ | ✅ | ✅ | Attacker-side `HAS_CHAR_DAMAGED_*` -> `PlayerDamage` |
| Headshots and body hits | 🟡 | 🟡 | 🟡 | ⬜ | Weapon damage multipliers partial; bone-level headshot pending |
| Damage calculation | ✅ | ✅ | ✅ | ✅ | Per-weapon damage table (`12..26`) + car speed scale |
| Armour absorption | ✅ | ✅ | ✅ | 🟡 | Native damage reduces armour first (`ADD_ARMOUR_TO_CHAR`) |
| Weapon recoil | 🟡 | 🟡 | 🟡 | ⬜ | Local recoil native; remote recoil subtlety in `aimTarget` |
| Melee hit registration | ✅ | ✅ | ✅ | ✅ | `HAS_CHAR_DAMAGED_CHAR` + striker phase contact |
| Weapon pickup and dropping | 🔌 | ⬜ | ⬜ | ⬜ | Shared pickup table planned |
| Weapon ownership | 🟡 | 🟡 | 🟡 | ⬜ | Active weapon validated; full inventory tracking pending |
| Weapon-specific firing effects | ✅ | ✅ | ✅ | ✅ | Native `TASK_SHOOT_AT_COORD` muzzle flash & casings |
| Bullet holes and impact effects | ✅ | ✅ | ✅ | 🟡 | Local bullet impact from remote `TASK_SHOOT_AT_COORD` |
| Glass breaking from gunfire | ✅ | ✅ | ✅ | 🟡 | `windowBrokenMask` (`IS_VEH_WINDOW_INTACT` -> `SMASH_CAR_WINDOW`) |
| Kill attribution | ✅ | ✅ | 🔌 | 🟡 | `obituary` / `obituary-deaths` + `playerDamageReport` |
| Death and kill events | ✅ | ✅ | ✅ | ✅ | `PlayerDeath` event + server `[Combat]` log |
| Combat event deduplication | ✅ | ✅ | ✅ | ✅ | Pairwise cooldown (`60ms` bullet, `220ms` melee/car) + shot cooldown |
| Lag compensation and hit validation | 🟡 | ✅ | 🟡 | 🟡 | Server checks range (`6.5m` melee / `16m` car / `220m` bullet) & alive state |

---

## 4. Explosions and Fire

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Grenade explosions | ✅ | ✅ | ✅ | 🟡 | `IS_EXPLOSION_IN_SPHERE` -> `GameEventType::Explosion` -> `ADD_EXPLOSION` |
| RPG explosions | ✅ | ✅ | ✅ | 🟡 | Captured & replicated via `GameEventType::Explosion` |
| Molotov impacts | ✅ | ✅ | ✅ | 🟡 | Captured via explosion sphere type + fire |
| Vehicle explosions | ✅ | ✅ | ✅ | ✅ | `VF_DEAD` -> `EXPLODE_CAR` |
| Barrel and environmental explosions | ✅ | ✅ | ✅ | 🟡 | `IS_EXPLOSION_IN_SPHERE` nearby blast relay |
| Explosion position and radius | ✅ | ✅ | ✅ | 🟡 | `vecA` + clamped `valueA` (`0.5..25.0m`) |
| Explosion damage and impulse | ✅ | ✅ | ✅ | 🟡 | Remote `ADD_EXPLOSION` applies local native physics & damage |
| Explosion knockback | ✅ | ✅ | ✅ | 🟡 | Native `ADD_EXPLOSION` blast impulse + `PMF_RAGDOLL` |
| Chain reactions | ✅ | ✅ | ✅ | ⬜ | Multiple `EXPLODE_CAR` events replicate chained blasts |
| Explosion sounds and visual effects | ✅ | ✅ | ✅ | 🟡 | `ADD_EXPLOSION` (`playsound=1, novisual=0`) |
| Fire creation | 🟡 | 🟡 | 🟡 | ⬜ | `START_CAR_FIRE` active; `GameEventType::Fire` ground fire handler planned |
| Fire persistence | ✅ | ✅ | ✅ | 🟡 | `VF_BURNING` state flag synced in `VSG_HEALTH` |
| Fire spread | ⬜ | ⬜ | ⬜ | ⬜ | Native local spread only |
| Fire damage | 🟡 | 🟡 | 🟡 | ⬜ | Local burning car/fire inflicts native HP loss -> `PSG_HEALTH` |
| Fire extinguishing | ✅ | ✅ | ✅ | 🟡 | `EXTINGUISH_CAR_FIRE` when `VF_BURNING` clears |
| Burning vehicles | ✅ | ✅ | ✅ | ✅ | `IS_CAR_ON_FIRE` -> `START_CAR_FIRE` / `EXTINGUISH_CAR_FIRE` |
| Burning NPCs and objects | 🟡 | ⬜ | ⬜ | ⬜ | `PedStateSnapshot` burning flag planned |
| Smoke effects | ✅ | ✅ | ✅ | ✅ | Driven by synced `engineHealth`, `VF_BURNING`, & burnout skids |
| Destruction and debris | ✅ | ✅ | ✅ | ✅ | `EXPLODE_CAR`, `BREAK_CAR_DOOR`, `SMASH_CAR_WINDOW` |
| Explosion event deduplication | ✅ | ✅ | ✅ | 🟡 | Server `350ms` / `4m` explosion dedup + client `450ms` cooldown |

---

## 5. Vehicle Synchronization

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Vehicle creation and deletion | ✅ | ✅ | ✅ | ✅ | `VehicleCreate`/`VehicleDestroy` + `CloneCreate`/`CloneRemove` |
| Vehicle network ID | ✅ | ✅ | ✅ | ✅ | `0x20000000 | entityId` canonical NetID |
| Vehicle position and rotation | ✅ | ✅ | ✅ | ✅ | `VSG_TRANSFORM` (`position`, `rotation`, `quaternion`) |
| Vehicle velocity and angular velocity | ✅ | ✅ | ✅ | ✅ | `VSG_LIN_VEL`, `VSG_ANG_VEL` |
| Vehicle acceleration and braking | ✅ | ✅ | ✅ | ✅ | `VSG_CONTROLS` (`m_fGasPedal`, `m_fBrakePedal`) + burnout spin |
| Steering angle | ✅ | ✅ | ✅ | ✅ | `CVehicle + 0x10C4 / 0x10C8` + `SET_VEHICLE_STEER_BIAS` |
| Wheel rotation | ✅ | ✅ | ✅ | 🟡 | `TASK_CAR_TEMP_ACTION(30)` burnout spin + forward speed spin |
| Suspension | ⬜ | ⬜ | ⬜ | ⬜ | Native local suspension only |
| Vehicle pitch and roll | ✅ | ✅ | ✅ | ✅ | `Quaternion` Slerp + `shared-world` slope quaternion |
| Vehicle airborne and landing states | ✅ | ✅ | ✅ | ✅ | `VF_IN_AIR` / `VF_UPSIDEDOWN` |
| Vehicle collisions | ✅ | ✅ | ✅ | 🟡 | Car-vs-player impact events; car-vs-car ownership yield |
| Collision damage and deformation | ✅ | ✅ | ✅ | 🟡 | `VehicleDamage` event -> `DAMAGE_CAR` impulse on remote |
| Engine health | ✅ | ✅ | ✅ | ✅ | `GET/SET_ENGINE_HEALTH` |
| Body health | ✅ | ✅ | ✅ | ✅ | `GET/SET_CAR_HEALTH` + `FIX_CAR` repair |
| Fuel tank health | ⬜ | ⬜ | ⬜ | ⬜ | `Get/SetPetrolTankHealth` native wired for future hook |
| Tyre health | 🟡 | 🟡 | 🟡 | ⬜ | Binary burst state via `tyreBurstMask` |
| Tyre punctures and blowouts | ✅ | ✅ | ✅ | ✅ | `IS_CAR_TYRE_BURST` -> `BURST_CAR_TYRE` + `FIX_CAR_TYRE` |
| Individual wheel damage | ✅ | ✅ | ✅ | ✅ | `tyreBurstMask` bits `0..7` |
| Door damage | ✅ | ✅ | ✅ | ✅ | `doorDamagedMask` -> `BREAK_CAR_DOOR` |
| Hood and trunk state | ✅ | ✅ | ✅ | ✅ | Doors `4` (hood) & `5` (trunk) in `doorAngle[6]` |
| Window damage and glass breaking | ✅ | ✅ | ✅ | ✅ | `windowBrokenMask` (`IS_VEH_WINDOW_INTACT` -> `SMASH_CAR_WINDOW`) |
| Vehicle colours | ✅ | ✅ | ✅ | ✅ | `colorPrimary/Secondary/Extra1/Extra2` |
| Vehicle modifications | 🟡 | 🟡 | 🟡 | ⬜ | Extras `1..12` synced; full modkit slots limited in GTA IV |
| Vehicle extras and liveries | ✅ | ✅ | ✅ | ✅ | `VSG_EXTRAS`: `extrasMask` `1..12` + `livery` |
| Vehicle dirt | ✅ | ✅ | ✅ | ✅ | `dirtLevel` (`GET/SET_VEHICLE_DIRT_LEVEL`) |
| Engine on/off | ✅ | ✅ | ✅ | ✅ | `VF_ENGINE_ON` -> `SET_CAR_ENGINE_ON` |
| Engine starting and stalling | 🟡 | 🟡 | 🟡 | ⬜ | Linked to `engineHealth` & `VF_ENGINE_ON` |
| Engine RPM | ⬜ | ⬜ | ⬜ | ⬜ | Derived locally from speed & `m_fGasPedal` |
| Gear | ⬜ | ⬜ | ⬜ | ⬜ | Derived locally; `CVehicle + 0x10C0` identified for future |
| Handbrake | ✅ | ✅ | ✅ | 🟡 | `VF_HANDBRAKE` -> `TASK_CAR_TEMP_ACTION(22)` slide |
| Headlights and high beams | ✅ | ✅ | ✅ | ✅ | `VF_LIGHTS_ON` (`CVehicle + 0x1112` + `H`) -> `FORCE_CAR_LIGHTS` |
| Brake and reverse lights | ✅ | ✅ | ✅ | 🟡 | Driven by replicated `m_fBrakePedal` & negative `m_fGasPedal` |
| Indicators and hazard lights | 🟡 | 🟡 | 🟡 | ⬜ | `SetVehIndicatorlights` hash verified; keybinding/UI planned |
| Horn | ✅ | ✅ | ✅ | ✅ | `VF_HORN_ON` (`IS_PLAYER_PRESSING_HORN`) -> `SOUND_CAR_HORN` |
| Sirens and emergency lights | ✅ | ✅ | ✅ | ✅ | `VF_SIREN_ON` + `VF_SIREN_NO_DRIVER` |
| Vehicle radio station | ✅ | ✅ | ✅ | ✅ | `radioStation` in `VSG_EXTRAS` -> passenger `RETUNE_RADIO_STATION` |
| Vehicle occupants | ✅ | ✅ | ✅ | ✅ | `driverPlayerId` + per-player `seatIndex` |
| Driver and passenger seats | ✅ | ✅ | ✅ | ✅ | Exact seat `0..N`, `F` passenger auto-seat entry |
| Seat switching | ✅ | ✅ | ✅ | ✅ | Reliable `PlayerEnterVeh` seat change |
| Entering and exiting vehicles | ✅ | ✅ | ✅ | ✅ | `PMF_ENTERING_VEH`, first-entry `localEnteringVehHandle_` lock |
| Vehicle hijacking | ✅ | ✅ | ✅ | ✅ | Blocks hijacking active remote driver; safe ambient hijack |
| Vehicle locking and unlocking | ✅ | ✅ | ✅ | ✅ | `lockStatus`, `VF_LOCKED` -> `LOCK_CAR_DOORS` |
| Vehicle alarms | ✅ | ✅ | ✅ | 🟡 | `VF_ALARM` -> `SET_VEH_ALARM` / `TRIGGER_VEH_ALARM` |
| Vehicle ownership and keys | 🔌 | 🔌 | 🔌 | 🟡 | Managed via `vehcontrol` / `rp` / `carshop` resources |
| Fuel capacity and current fuel | ✅ | 🟡 | 🔌 | 🟡 | `VSG_TELEMETRY` (`fuel`, `mileage`) in `VehicleStateSnapshot` |
| Fuel consumption and mileage | ✅ | 🟡 | 🔌 | 🟡 | Schema & VKRP HUD support |
| Fuel leakage | ⬜ | ⬜ | ⬜ | ⬜ | Planned |
| Refuelling | 🔌 | 🔌 | 🔌 | 🟡 | VKRP `gas.lua` resource |
| Empty fuel engine shutdown | 🔌 | 🔌 | 🔌 | 🟡 | `SET_CAR_ENGINE_ON(0)` via `gas.lua` |
| Vehicle towing | ⬜ | ⬜ | ⬜ | ⬜ | Towrope / flatbed attach planned |
| Trailer attachment and detachment | ⬜ | ⬜ | ⬜ | ⬜ | Planned |
| Vehicle attachments | 🟡 | 🟡 | 🟡 | ⬜ | `ObjectSyncGroup.attachedToNetId` schema ready |
| Vehicle fire and destruction | ✅ | ✅ | ✅ | ✅ | `VF_BURNING` + `VF_DEAD` -> `START_CAR_FIRE` / `EXPLODE_CAR` |
| Vehicle persistence | ✅ | ✅ | ✅ | ✅ | Server keeps vehicle state when streamed out / unoccupied |
| Vehicle respawn | 🔌 | 🔌 | 🔌 | 🟡 | Handled by spawn / admin resources |
| Vehicle ownership migration | ✅ | ✅ | ✅ | ✅ | `HandlePlayerDisconnect` + `RebalanceAuthority` + `authorityEpoch` |
| Vehicle recovery after stream-in | ✅ | ✅ | ✅ | ✅ | `CloneCreate` sends full current vehicle snapshot |

---

## 6. Special Vehicle Synchronization

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Motorcycles and leaning | ✅ | ✅ | 🟡 | 🟡 | `VehicleKind::Bike` slerp + `18.f` blend in `DriveVehicle` |
| Motorcycle wheelies and stoppies | ✅ | ✅ | 🟡 | 🟡 | Pitch/quaternion replicated via `VSG_TRANSFORM` |
| Motorcycle rider falling off | ✅ | ✅ | ✅ | ✅ | `PMF_RAGDOLL` + exit vehicle state |
| Bicycle pedalling and movement | ⬜ | ⬜ | ⬜ | ⬜ | No bicycles in vanilla GTA IV (`IV 1.0.7.0`) |
| Boats and movement | ✅ | ✅ | ✅ | ✅ | `VehicleKind::Boat` buoyancy Z tolerance (`.38f`) |
| Boat steering and sinking | ✅ | ✅ | 🟡 | 🟡 | `steeringAngle` + `VF_IN_WATER` / `VF_DEAD` |
| Helicopter movement and rotation | ✅ | ✅ | ✅ | ✅ | `VehicleKind::Aircraft` 3D airborne `DriveVehicle` |
| Helicopter rotor animation | ✅ | ✅ | ✅ | 🟡 | `SET_HELI_BLADES_FULL_SPEED` when `VF_ENGINE_ON` |
| Helicopter rotor damage | 🟡 | 🟡 | 🟡 | ⬜ | Linked to `engineHealth` |
| Aircraft movement / gear / destruction | ✅ | ✅ | 🟡 | 🟡 | `VehicleKind::Aircraft` (no fixed-wing flyables in IV base) |
| Truck and trailer movement | 🟡 | 🟡 | 🟡 | ⬜ | Truck tractor synced; trailer hitching planned |
| Emergency vehicle sirens and lights | ✅ | ✅ | ✅ | ✅ | `VF_SIREN_ON` + `VF_SIREN_NO_DRIVER` + extras lightbars |
| Vehicle-specific weapons and animations | ⬜ | ⬜ | ⬜ | ⬜ | Annihilator miniguns / APC cannon planned |

---

## 7. NPC and Pedestrian Synchronization

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| NPC creation and deletion | ✅ | ✅ | ✅ | ✅ | `shared-world` (`world:in`/`world:out`) + `ReplicationWorld` `Ped` |
| NPC model and appearance | ✅ | ✅ | 🟡 | ✅ | Deterministic server model hash |
| NPC position, rotation & velocity | ✅ | ✅ | ✅ | ✅ | 20 Hz `(x,y,z,h,vx,vy,vz)` in `shared-world` & `PedSyncGroup` |
| Walking, running, idle, turning & stopping | ✅ | ✅ | ✅ | ✅ | `TaskGoStraightToCoord` without velocity skating + `ClearCharTasks` |
| NPC pathfinding & obstacle avoidance | ✅ | ✅ | ✅ | ✅ | Simulated by authoritative AI owner (`owner` lease) |
| NPC entering/exiting/driving/passengers | 🟡 | 🟡 | 🟡 | 🟡 | Ambient drivers synced via `shared-world` `traffic` |
| NPC fleeing & reactions (gunfire/explosions/horns) | 🟡 | 🟡 | 🟡 | ⬜ | Simulated on owner; velocity/ragdoll replicated at 20 Hz |
| NPC fighting & aiming/shooting/reloading | 🟡 | 🟡 | 🟡 | ⬜ | `PedSyncGroup` (`NSG_COMBAT`, `NSG_TASK`) schema ready; `shared-world` task relay planned |
| NPC ragdoll and recovery | ✅ | ✅ | ✅ | ✅ | `SwitchPedToRagdoll` / `SwitchPedToAnimated` verified in `sync_lab` |
| NPC health and death | ✅ | ✅ | ✅ | ✅ | `hp` + `deadFlag` (`SetCharHealth(0)`) synced across clients |
| NPC corpse persistence & cleanup | ✅ | ✅ | ✅ | 🟡 | Owner/viewer visibility lifecycle |
| NPC dropped weapons | ⬜ | ⬜ | ⬜ | ⬜ | Planned |
| NPC AI authority, migration & recovery | ✅ | ✅ | ✅ | ✅ | Closest viewer lease + `e.skip` stall recovery + `RebalanceAuthority` |

---

## 8. Ambient Traffic Synchronization

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Traffic vehicle spawning & despawning | ✅ | ✅ | ✅ | ✅ | Server `populate()` via `world:probe` / `world:node` |
| Local single-player density suppression | ✅ | ✅ | ✅ | ✅ | `SET_CAR_DENSITY_MULTIPLIER(0)` etc. every 500ms |
| Vehicle model & colour consistency | ✅ | ✅ | ✅ | ✅ | Server selects model + deterministic `(id * 17) % 128` color |
| Traffic movement, speed, pitch/roll & slopes | ✅ | ✅ | ✅ | ✅ | 20 Hz `(vx,vy,vz,pitch,roll)` + `SetVehicleQuaternion` |
| Traffic collisions, damage, fire & sirens | ✅ | ✅ | ✅ | ✅ | Synced via `hp`, `flags` (dead/burning/siren) |
| Traffic vehicle theft / hijacking | ✅ | ✅ | ✅ | ✅ | Safe hijack keeps car alive for `VehicleCreate` handover |
| Parked vehicle spawning & locking | 🟡 | 🟡 | 🟡 | ⬜ | Stationary leased cars supported; dedicated parked pool planned |
| Traffic AI ownership, migration & recovery | ✅ | ✅ | ✅ | ✅ | Dynamic epoch-guarded lease migration |

---

## 9. Police and Emergency Services

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Wanted level & detection | 🔌 | ⬜ | ⬜ | ⬜ | Currently local/script; shared police sync planned |
| Police pursuits, roadblocks & choppers | ⬜ | ⬜ | ⬜ | ⬜ | Planned via `ReplicationWorld` `Ped`/`Vehicle` groups |
| Ambulance / Paramedic / Fire truck | 🔌 | ⬜ | ⬜ | ⬜ | Resource-scripted via `medic`/`rp` |

---

## 10. World and Environment

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Weather state & rain/storm transitions | ✅ | ✅ | ✅ | ✅ | `WorldSync` + `FORCE_WEATHER_NOW` |
| Time of day & server clock progression | ✅ | ✅ | ✅ | ✅ | `WorldSync` + client `syncedTimeAnchorMs_` (`2000ms`/min timeline) |
| Street/building lights & traffic lights | 🟡 | ⬜ | 🟡 | ⬜ | Follows synced `hour`/`minute` locally |
| Environmental fires & explosions | ✅ | ✅ | ✅ | 🟡 | `GameEventType::Explosion` + burning cars |
| Shared world destruction | 🟡 | 🟡 | 🟡 | ⬜ | Vehicle/window/door destruction synced; prop break events planned |

---

## 11. Objects and Props

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Object creation, model, pos & rot | ✅ | ✅ | 🟡 | ✅ | `shared-world` `prop` + `ObjectSyncGroup` (`OSG_*`) |
| Object velocity, physics & attachments | ✅ | 🟡 | ⬜ | ✅ | `OSG_PHYSICS` & `OSG_STATE` tested in C++; live adapter wire pending |
| Doors, gates, breakable glass & debris | 🟡 | 🟡 | 🟡 | ⬜ | Vehicle doors/windows done; world doors planned |
| Object restoration after stream-in | ✅ | ✅ | 🟡 | ✅ | `ReplicationWorld` baseline + `shared-world` `world:in` |

---

## 12. Interiors and Interactions

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Interior entry/exit, visibility & streaming | 🔌 | 🔌 | 🔌 | 🟡 | Supported via resource scripts (`store`, `rp`, `bankrob`) |
| Garages, safehouses, shops, ATMs, vending | 🔌 | 🔌 | 🔌 | 🟡 | VKRP Lua resources + NUI |
| Shared interaction locks & completion | 🔌 | 🔌 | ⬜ | ⬜ | Server resource state planned |

---

## 13. Audio and Voice

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Footsteps, jump, landing, punch, gunfire, reload | ✅ | ✅ | ✅ | ✅ | Driven natively on remote peds via synced tasks/clips/shots |
| Dry-fire mechanical click (0-ammo) | — | — | ✅ | ✅ | Custom 44.1kHz PCM trigger click |
| Explosion & glass breaking sounds | ✅ | ✅ | ✅ | 🟡 | `ADD_EXPLOSION` + `SMASH_CAR_WINDOW` |
| Vehicle engine, RPM, gear, skids, collisions | ✅ | ✅ | ✅ | 🟡 | Driven via replicated `m_fGasPedal`, `m_fBrakePedal`, skids, speed |
| Horns, sirens & passenger vehicle radio | ✅ | ✅ | ✅ | ✅ | `SOUND_CAR_HORN`, `SWITCH_CAR_SIREN`, `RETUNE_RADIO_STATION` |
| Proximity voice chat & attenuation | 🔌 | 🔌 | 🔌 | ⬜ | `voicechat` resource stubbed; native WebRTC/VoIP audio planned |

---

## 14. Missions and Scripted Events

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Scripted NPCs / vehicles / objects | ✅ | ✅ | ✅ | ✅ | `FourMWorld` + Lua natives (`CreateCar`, `CreateChar`, etc.) |
| Mission markers, blips, checkpoints & GPS | 🔌 | 🔌 | 🔌 | 🟡 | CitizenIV natives in `client_lua.cpp` |
| Shared objectives, dialogue & cutscenes | 🔌 | 🔌 | ⬜ | ⬜ | Co-op resource layer planned |

---

## 15. Player Inventory and Equipment

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Weapon inventory & active equipment | 🟡 | 🔌 | 🟡 | 🟡 | Active weapon synced; VKRP `inventory` resource manages items |
| Clothing components, textures & props | ✅ | ✅ | ✅ | ✅ | `PlayerAppearance` (`11` components + `3` props) |
| Character model & model changes | ✅ | ✅ | ✅ | ✅ | `modelHash` + `M_Y_MULTIPLAYER` enforcement |
| Player emotes & phone open/closed state | ✅ | 🔌 | ✅ | ✅ | Emotes via `ObserveScriptAnimation`; phone UI via NUI |

---

## 16. Map, Blips and Navigation

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Player blips & map tracking | — | — | ✅ | ✅ | `ADD_BLIP_FOR_CHAR` per synced remote ped + map 2D tiles |
| Custom blips, waypoints, GPS & checkpoints | 🔌 | 🔌 | 🔌 | 🟡 | Supported via Lua native layer |

---

## 17. Networking and Replication Engine

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Reliable UDP & unreliable sequenced channels | ✅ | ✅ | ✅ | ✅ | `ReliablePeer`, `PF_RELIABLE`, `PF_SEQUENCED`, `PF_ORDERED` |
| Acknowledgements, loss detection, duplicates, ordering | ✅ | ✅ | ✅ | ✅ | Sequence bitmasks & retry queue (`fourm_unit_tests`) |
| MTU-aware batching (`CloneBatch`, `StateBatch`) | ✅ | ✅ | ✅ | ✅ | Verified in `replication_lab.mjs` |
| Entity IDs, ownership, epochs & migration | ✅ | ✅ | ✅ | ✅ | `ReplicationWorld` + `AuthorityChange` |
| Sync-tree dirty bitmasks & delta serialization | ✅ | ✅ | ✅ | ✅ | `PSG_*` (`10` groups), `VSG_*` (`13` groups), `NSG_*`, `OSG_*` |
| Packet quantization (Smallest-3 quat + Fixed16/Fixed24) | ✅ | ✅ | ✅ | ✅ | `WriteQuatCompressed` (4B), `WriteVec3Fixed16` (6B) & `WriteVec3Fixed24` (9B, 1mm) verified in `fourm_unit_tests` |
| ANM1 metadata & upper-body blending | ✅ | ✅ | ✅ | ✅ | `animBlendIn`, `animSpeed`, `animFlags` (`PAF_UPPER_BODY`/`PAF_LOOP`/`PAF_HOLD_LAST`), `animStartPhase` + `0x34574B2A` |
| Routing Buckets & instanced entity culling | ✅ | ✅ | ✅ | ✅ | `SetPlayerRoutingBucket`, `SetEntityRoutingBucket`, `GetPlayerRoutingBucket` (`WeaponFire` & `StateBagUpdate` isolated) |
| Replicated State Bags (`GlobalState`, `Player`, `Entity`) | ✅ | ✅ | ✅ | ✅ | `PacketType::StateBagUpdate`, `SpatialGrid`-scoped `entity:` bags via `IsEntityRelevantToClient` (verified in `fourm_unit_tests`) |
| `shared-world` NPC/traffic `CloneBatch` bridge | ✅ | ✅ | ✅ | ✅ | `SyncWorldPedState`/`SyncWorldTrafficState` streamed over unreliable `CloneBatch` |
| Baseline recovery & reconciliation | ✅ | ✅ | ✅ | ✅ | `BaselineAck` / `BaselineReq` + `2500ms` refresh |
| Snapshot interpolation & velocity extrapolation | ✅ | — | ✅ | ✅ | `MotionTrack` jitter buffer + `CheckedVelocity` |
| Spatial hash grid & stream-in/out hysteresis | ✅ | ✅ | ✅ | ✅ | `100m` `SpatialGrid`, verified in `replication_lab.mjs` |
| Adaptive cadence & stationary deduplication | ✅ | ✅ | ✅ | ✅ | Server `25/80/250ms`; Client `25/50/120ms` + dirty skip + `450ms` keepalive |
| Late-join baseline & reconnect recovery | ✅ | ✅ | ✅ | ✅ | `CloneCreate` full state + session reset |

---

## 18. Streaming and Resource System

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Manifest parsing (`__resource.lua` / `fxmanifest.lua`) | ✅ | ✅ | ✅ | ✅ | Includes `files`, `map`, `data_file`, `exports`, `[category]` folders |
| Dependency ordering, HTTP download & FNV-1a verification | ✅ | ✅ | ✅ | ✅ | `HttpDiscoveryServer` + `FourMLauncher` cache check |
| Custom `.wft` vehicle & `.wtd` texture streaming | ✅ | ✅ | ✅ | ✅ | `ResourceManager` `stream/` scanner + `rage::fiPackfile` `RSC\x05` hook |
| GTA IV 1.0.7.0 Pool & Memory Expander | — | — | ✅ | 🟡 | Runtime `nomemrestrict` + expanded `VehicleStruct`/`Vehicles`/`Object`/`Task`/`PtrNode` pools |
| Isolated per-resource Lua `_ENV` & `exports[][]` | — | ✅ | ✅ | ✅ | Clean multi-resource isolation |
| Per-resource live hot-reload (`ensure` / `restart` / `stop`) | ✅ | ✅ | ✅ | 🟡 | `PacketType::ResourceCtrl` + HTTP file re-sync + client entity/blip/DUI/UI/Lua teardown & reload |

---

## 19. UI and Multiplayer Session

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Connection, player names, IDs, ping, scoreboard, chat | ✅ | ✅ | ✅ | ✅ | Native HUD + HTML chat/UI |
| Pause menu without freezing shared world | — | — | ✅ | ✅ | `CTimer::m_UserPause = 0` + live 3D Settings background |
| NUI focus & resource-scoped UI lifecycle | — | 🔌 | ✅ | ✅ | WebView2 `NuiHost` + script focus locks |
| 3D In-World WebView2 DUI (`CreateDui` / `DrawDui3D`) | — | — | ✅ | 🟡 | Offscreen `CapturePreview` + DX9 perspective quad (`AttachDuiToVehicle` supported); live render pending in-game test |

---

## 20. Security and Anti-Cheat

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Server-side entity creation & rate limits | ✅ | ✅ | — | ✅ | `VehicleCreate` `350ms` cooldown + `16`-vehicle limit |
| Ownership, epoch & stale-update rejection | ✅ | ✅ | — | ✅ | `ReplicationWorld` `authorityEpoch` + `rejectedStaleUpdates` |
| Weapon, fire-rate, damage & explosion validation | ✅ | ✅ | — | 🟡 | 500ms lag-compensated hit history ring (`PlayerHistSample` + capsule ray check) + `160m` explosion range & `350ms` dedup |
| Teleport / speed / packet flood protection | ✅ | ✅ | — | 🟡 | `250 pkt/s` per-client limiter, `ValidPlayerState`/`ValidVehicleState` |

---

## 21. Edge Cases and Recovery

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Simultaneous car entry / seat conflicts | ✅ | ✅ | ✅ | 🟡 | Server `ReleaseSeat`/`OccupySeat` + `isRemoteDrivenCar` |
| Owner disconnect while occupied / ragdolling / moving | ✅ | ✅ | ✅ | ✅ | `HandlePlayerDisconnect` migrates entities with bumped `authorityEpoch` |
| Repeated stream-in/out & late-join while active | ✅ | ✅ | ✅ | ✅ | Tested in `replication_lab.mjs` (gamma leave/return) |
| First-entry car protection & ambient steal handover | ✅ | ✅ | ✅ | 🟡 | `localEnteringVehHandle_` lock + `shared-world` hijack detach |

---

## 22. Diagnostics and Testing

| Feature | P | S | C | V | Notes / Implementation Reference |
|---|:-:|:-:|:-:|:-:|---|
| Packet, jitter, age, error & bandwidth telemetry | ✅ | ✅ | ✅ | ✅ | `[Sync] rttMs/retries/rx/tx` + `[Motion]` jitter/delay/error logs |
| Automated unit & C++ replication tests | — | ✅ | ✅ | ✅ | `fourm_unit_tests` (`ctest` 100% pass) |
| Automated headless multi-client sync labs | — | ✅ | ✅ | ✅ | `tests/sync_lab.mjs` (6 suites) & `tests/replication_lab.mjs` |
| Packet-loss & reorder simulation | — | ✅ | ✅ | ✅ | Built into `sync_lab.mjs` & `test_protocol.cpp` |
| SEH Minidump Crash Catcher & Native Trace | — | — | ✅ | 🟡 | `MiniDumpWriteDump` (`fourm_crash_*.dmp` + `FourM_Crash.txt` w/ `syncPhase`, `lastNativeHash`, & active Lua `resource`) |
| Live `F9` Netgraph & Resource Monitor (`resmon`) | — | — | ✅ | 🟡 | `VK_F9` / `/netgraph` / `/resmon` DX9 overlay (RTT, loss/retry, TX/RX KB/s, per-resource Lua CPU); live visual check pending |
| Client render performance monitor | — | — | ✅ | 🟡 | F8 `/stats` toggles frame rate, mean and peak intervals, and counts intervals of at least 33.33 ms. Each game launch writes `fourm_perf_<timestamp>_<pid>.log` beside the client log. Live overlay verification pending. |
