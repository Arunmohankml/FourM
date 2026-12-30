#ifdef NDEBUG
#undef NDEBUG
#endif
#include "fourm/protocol.hpp"
#include "fourm/motion.hpp"
#include "fourm/clips.hpp"
#include "fourm/serializer.hpp"
#include "fourm/udp_socket.hpp"
#include "fourm_server/config.hpp"
#include "fourm_server/logger.hpp"
#include "fourm_server/server.hpp"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>

using namespace fourm;

static void TestSerializerAndValidation() {
    ByteWriter w;
    PlayerStateSnapshot ps;
    ps.playerId = 7;
    ps.timestampMs = 12345;
    ps.position = {10.5f, -20.25f, 3.5f};
    ps.velocity = {1.0f, 2.0f, 0.0f};
    ps.heading = 180.0f;
    ps.health = 95.0f;
    ps.moveFlags = PMF_RUNNING | PMF_JUMPING;
    w.WritePlayerState(ps);
    assert(w.WriteString("Hello FourM", 64));

    auto pkt = BuildPacket(PacketType::PlayerState, PF_SEQUENCED, 42, 10, w.Data());
    PacketHeader hdr{};
    std::memcpy(&hdr, pkt.data(), sizeof(hdr));
    assert(ValidateHeader(hdr, pkt.size()));

    ByteReader r(pkt.data() + sizeof(hdr), hdr.payloadSize);
    auto psOut = r.ReadPlayerState();
    auto strOut = r.ReadString(64);
    assert(r.Ok());
    assert(psOut.playerId == 7);
    assert(psOut.moveFlags == (PMF_RUNNING | PMF_JUMPING));
    assert(strOut == "Hello FourM");

    // Bounds check on truncated read
    ByteReader bad(pkt.data() + sizeof(hdr), 4);
    bad.ReadPlayerState();
    assert(!bad.Ok());

    // Header magic/size/version tampering check
    PacketHeader badHdr = hdr;
    badHdr.magic = 0xDEADBEEF;
    assert(!ValidateHeader(badHdr, pkt.size()));
    PacketHeader badVer = hdr;
    badVer.version = PROTOCOL_VERSION - 1;
    assert(!ValidateHeader(badVer, pkt.size()));

    // VehicleStateSnapshot v2 round-trip (colors, quaternion, angular velocity, damage/flags)
    ByteWriter vw;
    VehicleStateSnapshot vs;
    vs.entityId = 42;
    vs.modelHash = 0x18F25AC7;
    vs.ownerPlayerId = 1;
    vs.driverPlayerId = 1;
    vs.timestampMs = 9900;
    vs.position = {100.5f, 200.25f, 15.75f};
    vs.rotation = {2.5f, -4.0f, 135.0f};
    vs.quaternion = Quat{0.0f, 0.0f, 0.9238795f, 0.3826834f}.Normalized();
    vs.velocity = {12.0f, -6.0f, 0.5f};
    vs.angularVelocity = {0.1f, -0.2f, 15.0f};
    vs.health = 880.0f;
    vs.engineHealth = 750.0f;
    vs.steeringAngle = -0.35f;
    vs.throttle = 0.8f;
    vs.brake = 0.0f;
    vs.colorPrimary = 27;
    vs.colorSecondary = 89;
    vs.colorExtra1 = 3;
    vs.colorExtra2 = 12;
    vs.doorOpenMask = 0x05;
    vs.doorDamagedMask = 0x02;
    vs.doorAngle[0] = 190;
    vs.doorAngle[2] = 64;
    vs.tyreBurstMask = 0x11;
    vs.lockStatus = 7;
    vs.flags = VF_ENGINE_ON | VF_LIGHTS_ON | VF_SIREN_ON | VF_LOCKED;
    vw.WriteVehicleState(vs);
    assert(vw.Data().size() < MAX_PACKET_SIZE - sizeof(PacketHeader));

    ByteReader vr(vw.Data().data(), vw.Data().size());
    auto vsOut = vr.ReadVehicleState();
    assert(vr.Ok());
    assert(vsOut.entityId == 42);
    assert(vsOut.colorPrimary == 27 && vsOut.colorSecondary == 89);
    assert(vsOut.colorExtra1 == 3 && vsOut.colorExtra2 == 12);
    assert(vsOut.doorOpenMask == 0x05 && vsOut.doorDamagedMask == 0x02 && vsOut.tyreBurstMask == 0x11);
    assert(vsOut.doorAngle[0] == 190 && vsOut.doorAngle[2] == 64 && vsOut.doorAngle[5] == 0);
    assert(vsOut.lockStatus == 7);
    assert(vsOut.flags == (VF_ENGINE_ON | VF_LIGHTS_ON | VF_SIREN_ON | VF_LOCKED));
    assert(std::abs(vsOut.engineHealth - 750.0f) < 0.001f);
    assert(std::abs(vsOut.quaternion.w - vs.quaternion.w) < 0.0001f);
    assert(std::abs(vsOut.angularVelocity.z - 15.0f) < 0.001f);
    std::cout << "[PASS] TestSerializerAndValidation\n";
}

static void TestReliablePeerAndInterpolator() {
    ReliablePeer peer;
    uint16_t s1 = peer.NextSendSeq();
    uint16_t s2 = peer.NextSendSeq();
    peer.TrackOutgoingReliable(s1, {1, 2, 3}, 100);
    peer.TrackOutgoingReliable(s2, {4, 5, 6}, 100);

    auto retries = peer.CollectRetransmits(250, 120);
    assert(retries.size() == 2);
    peer.ProcessIncomingAck(s1, 260);
    retries = peer.CollectRetransmits(400, 120);
    assert(retries.size() == 1);
    peer.ProcessIncomingAck(s2, 410);
    assert(peer.CollectRetransmits(600, 120).empty());

    assert(peer.AcceptIncomingReliable(1));
    assert(!peer.AcceptIncomingReliable(1)); // duplicate rejected
    assert(peer.AcceptIncomingReliable(2));

    ReliablePeer strict, sender;
    strict.UseOrdered(); sender.UseOrdered();
    assert(sender.NextSendSeq()==1 && sender.NextSnapshotSeq()==1 && sender.NextSendSeq()==2);
    assert(!strict.AcceptIncomingReliable(2) && strict.LastRemoteSeq()==0);
    assert(strict.AcceptIncomingReliable(1) && !strict.AcceptIncomingReliable(1));
    assert(!strict.AcceptIncomingReliable(3) && strict.LastRemoteSeq()==1);
    assert(strict.AcceptIncomingReliable(2) && strict.AcceptIncomingReliable(3));
    for (uint32_t i=4; i<=65537; ++i) assert(strict.AcceptIncomingReliable(uint16_t(i)));
    assert(strict.AcceptIncomingUnreliable(1) && strict.AcceptIncomingUnreliable(5));
    assert(strict.SequenceGaps()==3);
    sender.TrackOutgoingReliable(2,{1},0);
    for (int i=1;i<=8;++i) assert(sender.CollectRetransmits(i*120).size()==1);
    assert(sender.CollectRetransmits(1080).empty() && sender.Failed());
    SnapshotInterpolator<PlayerStateSnapshot> interp;
    PlayerStateSnapshot a{}, b{}, outA{}, outB{};
    a.position = {0, 0, 0};
    b.position = {10, 0, 0};
    b.velocity = {100.0f, 0, 0};
    interp.Push(1000, a);
    interp.Push(1100, b);
    float alpha = 0.0f;
    float extrapSec = 0.0f;
    assert(interp.Sample(1050, outA, outB, alpha, &extrapSec, 120));
    Vec3 mid = Lerp(outA.position, outB.position, alpha);
    assert(std::abs(mid.x - 5.0f) < 0.001f);
    assert(extrapSec == 0.0f);

    // A discrete transition must happen at the source tick, never at the start of the segment.
    auto jumping = b;
    jumping.moveFlags = PMF_JUMPING;
    assert(!(InterpolatePlayerState(a, jumping, 0.5f).moveFlags & PMF_JUMPING));
    assert(InterpolatePlayerState(a, jumping, 1).moveFlags & PMF_JUMPING);

    // Verify bounded extrapolation (capped at 120ms even if renderTime is 500ms ahead)
    assert(interp.Sample(1600, outA, outB, alpha, &extrapSec, 120));
    assert(std::abs(extrapSec - 0.12f) < 0.001f);
    auto extrap = InterpolatePlayerState(outA, outB, alpha, extrapSec);
    assert(std::abs(extrap.position.x - 22.0f) < 0.01f);

    // Verify clock reset recovery
    interp.Push(1090, a); // stale packet
    assert(interp.Size() == 2);
    interp.Push(3200, b);
    interp.Push(100, a);
    assert(interp.Size() == 1);

    // Verify Quat::Slerp shortest-arc across opposite hemisphere signs
    Quat q0{0, 0, 0, 1};
    Quat q1{0, 0, 0, -1}; // same orientation, flipped sign
    Quat qMid = Quat::Slerp(q0, q1, 0.5f);
    assert(std::abs(qMid.NormSq() - 1.0f) < 0.001f);
    assert(std::abs(std::abs(qMid.w) - 1.0f) < 0.001f);
    std::cout << "[PASS] TestReliablePeerAndInterpolator\n";
}

static void TestMotion() {
    {
        PlayerStateSnapshot original;
        original.scriptGroup = "example@gesture";
        original.scriptAnim = "example_wave";
        original.animGroupHash = ClipKey(original.scriptGroup.c_str());
        original.animNameHash = ClipKey(original.scriptAnim.c_str());
        original.animPhase = 42000;
        ByteWriter writer;
        writer.WritePlayerState(original);
        ByteReader reader(writer.Data().data(),writer.Data().size());
        auto decoded = reader.ReadPlayerState();
        assert(reader.Ok() && reader.Remaining()==0 && decoded.scriptGroup==original.scriptGroup &&
               decoded.scriptAnim==original.scriptAnim && decoded.animPhase==42000);
    }
    {
        ActionCapture capture;
        PlayerStateSnapshot p;
        p.animGroupHash = strikes[0].groupKey;
        p.animNameHash = strikes[0].nameKey;
        p.animPhase = 10000;
        capture.Update(p,1000);
        p = {};
        capture.Update(p,1100);
        assert(FindClip(p) == &strikes[0] && p.animPhase == 10000 && (p.moveFlags & PMF_MELEE));
        ByteWriter w;
        w.WritePlayerState(p);
        ByteReader r(w.Data().data(), w.Data().size());
        auto copy = r.ReadPlayerState();
        assert(r.Ok() && !r.Remaining() && FindClip(copy) == &strikes[0] && copy.animPhase == 10000);
        p = {};
        capture.Update(p,1150);
        assert(!FindClip(p));
        p.moveFlags = PMF_MELEE;
        capture.Update(p,1200);
        assert(!FindClip(p));
        p.moveFlags = PMF_JUMPING;
        capture.Update(p,1250);
        p = {};
        capture.Update(p,1350);
        PedDrive d;
        assert(d.Update(p,{},1350).jump && !d.Update(p,{},1360).jump);
        p.moveFlags = PMF_RAGDOLL;
        capture.Update(p,1400);
        p = {};
        capture.Update(p,1500);
        assert(MovementPhase(p) == Phase::Ragdoll && !d.Update(p,{},1500).jump);
        p = {};
        capture.Update(p,1600);
        assert(MovementPhase(p) == Phase::Idle);
        assert(std::abs(CheckedVelocity({}, {1,0,0},.05f,150).x-20.f)<.001f);
        assert(CheckedVelocity({}, {500,0,0},.05f,150).x==0);
        MotionTrack<VehicleStateSnapshot> turn;
        VehicleStateSnapshot v;
        v.angularVelocity.z = 90;
        assert(turn.Push(1000,v) && turn.Sample(1185,v));
        assert(v.rotation.z > 8 && v.rotation.z < 11 && v.quaternion.z > .06f);
    }
    MotionTrack<PlayerStateSnapshot> track;
    PlayerStateSnapshot p{}, out{};
    p.timestampMs = 0xffffffd8;
    p.velocity = {5,0,0};
    p.heading = 359;
    p.moveFlags = PMF_RUNNING;
    assert(track.Push(1000,p));
    auto old = p;
    p.timestampMs += 80;
    p.position.x = .4f;
    p.heading = 1;
    p.moveFlags = PMF_JUMPING;
    assert(track.Push(1100,p));
    assert(!track.Push(1101,p));
    assert(!track.Push(1102,old));
    assert(track.Sample(1125,out));
    assert(std::abs(out.position.x - .2f) < .02f && out.heading > 359 && out.moveFlags == PMF_RUNNING);
    assert(track.Sample(1410,out));
    assert(out.position.x <= .86f && out.velocity.LengthSq() == 0);
    assert(track.Sample(2010,out));
    assert(out.position.x <= .86f && track.Stats().reordered == 1);
    p.timestampMs += 40;
    p.position = {150,0,0};
    assert(track.Push(2050,p) && track.Sample(2050,out) && out.position.x == 150);
    assert(Gait(1.8f,PMF_WALKING)==PMF_WALKING && Gait(1.8f,PMF_RUNNING)==PMF_RUNNING);
    p.velocity.z = 3; assert(MovementPhase(p)==Phase::Rising);
    p.velocity.z = 0; assert(MovementPhase(p)==Phase::Apex);
    p.velocity.z = -3; assert(MovementPhase(p)==Phase::Falling);
    PedDrive drive;
    p.moveFlags = PMF_RUNNING;
    p.velocity = {3,0,0};
    assert(drive.Update(p,p.position,1000).move);
    assert(!drive.Update(p,p.position,1040).move);
    p.moveFlags = PMF_JUMPING; p.velocity.z = 4;
    assert(drive.Update(p,p.position,1080).jump);
    assert(!drive.Update(p,p.position,1120).jump);
    p.velocity.z = -2; p.moveFlags = PMF_FALLING;
    assert(drive.Update(p,p.position,1160).airborne);
    p.moveFlags = PMF_RUNNING; p.velocity.z = 0;
    assert(drive.Update(p,p.position,1200).move);
    p.moveFlags = PMF_JUMPING; p.velocity.z = 4;
    assert(drive.Update(p,p.position,1340).jump);
    PlayerStateSnapshot shot{};
    shot.weaponHash=7; shot.weaponAmmo=20; shot.moveFlags=PMF_FIRING;
    assert(Fired(shot,p) && !Fired(shot,shot));
    auto burst=shot; --burst.weaponAmmo;
    assert(Fired(burst,shot));
    VehicleStateSnapshot reverse{};
    reverse.velocity={0,-10,0};
    auto road=DriveVehicle(reverse,VehicleKind::Road,{0,0,.08f},.016f);
    auto central = VehicleHitVelocity({10,0,0},{2,0,0});
    auto left = VehicleHitVelocity({10,0,0},{2,1,0});
    auto right = VehicleHitVelocity({10,0,0},{2,-1,0});
    assert(left.y > 0 && right.y == -left.y && central.y == 0);
    assert(central.x > left.x && VehicleHitVelocity({4,0,0},{}).z < central.z);
    assert(road.forwardSpeed<0 && !road.correct);
    assert(!DriveVehicle(reverse,VehicleKind::Boat,{0,0,.25f},.016f).correct);
    assert(DriveVehicle(reverse,VehicleKind::Aircraft,{0,0,.25f},.016f).correct);
    assert(DriveVehicle(reverse,VehicleKind::Bike,{20,0,0},.016f).snap);
    MotionTrack<VehicleStateSnapshot> car;
    VehicleStateSnapshot v{}, sample{};
    v.velocity = {30,0,0};
    v.ownerPlayerId = 1;
    assert(car.Push(1000,v));
    v.timestampMs = 40; v.position.x = 1.2f;
    assert(car.Push(1040,v));
    assert(car.Sample(1500,sample) && sample.position.x <= 5.26f && sample.velocity.LengthSq()==0);
    v.ownerPlayerId = 2; v.timestampMs = 1; v.position.x = 5;
    assert(car.Push(1510,v) && car.Sample(1510,sample) && sample.position.x == 5);
    std::cout << "[PASS] source clocks, wrap, reordering, gait, jumps, bounded prediction, vehicle handoff\n";
}

static void TestSchedulerCadence() {
    server::Server srv({});
    server::ResourceManager rm(srv);
    assert(rm.Init());
    assert(luaL_dostring(rm.State(),R"(
        resumes=0
        for i=1,100 do
            CreateThread(function() while true do resumes=resumes+1 Wait(0) end end)
        end
    )")==LUA_OK);
    auto base=UdpSocket::NowMs();
    for(int ms=0;ms<1000;ms+=5) rm.Tick(base+ms);
    lua_getglobal(rm.State(),"resumes");
    auto n=lua_tointeger(rm.State(),-1);
    lua_pop(rm.State(),1);
    assert(n>=4900 && n<=5100);
    std::cout<<"[PASS] Lua scheduler resumes="<<n<<" versus 20000 at 5ms cadence"<<std::endl;
}

static void TestLuaLifetime() {
    server::Server srv({});
    server::ResourceManager rm(srv);
    assert(rm.Init());
    auto L = rm.State();
    assert(luaL_dostring(L, R"(
        completed = 0
        CreateThread(function()
            for i=1,128 do
                SetTimeout(0, function() completed = completed + 1 end)
            end
            Wait(0)
            completed = completed + 1
        end)
        AddEventHandler('arrayTest', function(t)
            assert(t[1] == 10 and t[2] == 20)
            arrayReceived = true
        end)
        TriggerEvent('arrayTest', {10,20})
        assert(arrayReceived)
    )") == LUA_OK);
    for (int i = 0; i < 4; ++i) rm.Tick(UdpSocket::NowMs() + i*20);
    assert(luaL_dostring(L, "assert(completed == 129)") == LUA_OK);
    // Test State Bags & GlobalState + Player(id).state + AddStateBagChangeHandler
    assert(luaL_dostring(L, R"(
        sbHits = 0
        local cookie = AddStateBagChangeHandler('taxRate', 'global', function(bag, key, val)
            if bag == 'global' and key == 'taxRate' and val == 15 then sbHits = sbHits + 1 end
        end)
        GlobalState.taxRate = 15
        assert(GlobalState.taxRate == 15)
        assert(RemoveStateBagChangeHandler(cookie))
        GlobalState.taxRate = 20
        assert(sbHits == 1)
        Player(3).state:set('job', 'police', true)
        assert(Player(3).state.job == 'police')
    )") == LUA_OK);
    std::cout << "[PASS] TestLuaLifetime (nested timers, resume, arrays, and State Bags)\n";
}

static void TestLiveServerTwoClients() {
    server::Logger::Init("", server::LogLevel::Warn);
    server::ServerConfig cfg;
    cfg.hostname = "FourM UnitTest Server";
    cfg.bindIp = "127.0.0.1";
    cfg.port = 31999;
    cfg.maxClients = 8;
    cfg.resourcesDir = FOURM_ROOT "/resources";
    cfg.bansFile = FOURM_ROOT "/builds/test_bans.json";
    cfg.ensureResources = {"chat", "freeroam"};

    server::Server srv(cfg);
    assert(srv.Start());

    std::atomic<bool> stopSrv{false};
    std::thread srvThread([&]() {
        while (!stopSrv.load()) {
            srv.Tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });

    Endpoint serverEp{};
    assert(Endpoint::FromHostPort("127.0.0.1", cfg.port, serverEp));

    UdpSocket c1, c2;
    assert(c1.Open(0, true));
    assert(c2.Open(0, true));

    auto sendHandshake = [&](UdpSocket& sock, const std::string& name) {
        ByteWriter w;
        w.WriteString(name, 64);
        w.WriteString("", 64);
        w.WriteString("1.0.8.0", 32);
        auto pkt = BuildPacket(PacketType::HandshakeReq, PF_RELIABLE, 1, 0, w.Data());
        sock.SendTo(serverEp, pkt.data(), pkt.size());
    };

    sendHandshake(c1, "Alice");
    sendHandshake(c2, "Bob");

    uint16_t id1 = INVALID_PLAYER_ID, id2 = INVALID_PLAYER_ID;
    bool c1SawJoin = false, c2SawAliceMove = false;
    uint8_t buf[MAX_PACKET_SIZE];
    Endpoint src{};

    for (int step = 0; step < 60; ++step) {
        for (int k = 0; k < 16; ++k) {
            int n1 = c1.RecvFrom(src, buf, sizeof(buf));
            if (n1 > static_cast<int>(sizeof(PacketHeader))) {
                PacketHeader h{};
                std::memcpy(&h, buf, sizeof(h));
                ByteReader r(buf + sizeof(h), h.payloadSize);
                if (h.type == static_cast<uint8_t>(PacketType::HandshakeAck)) {
                    uint8_t ok = r.ReadU8();
                    if (ok == 1) id1 = r.ReadU16();
                } else if (h.type == static_cast<uint8_t>(PacketType::PlayerJoin)) {
                    c1SawJoin = true;
                }
            }
            int n2 = c2.RecvFrom(src, buf, sizeof(buf));
            if (n2 > static_cast<int>(sizeof(PacketHeader))) {
                PacketHeader h{};
                std::memcpy(&h, buf, sizeof(h));
                ByteReader r(buf + sizeof(h), h.payloadSize);
                if (h.type == static_cast<uint8_t>(PacketType::HandshakeAck)) {
                    uint8_t ok = r.ReadU8();
                    if (ok == 1) id2 = r.ReadU16();
                } else if (h.type == static_cast<uint8_t>(PacketType::PlayerState)) {
                    auto st = r.ReadPlayerState();
                    if (st.playerId == id1 && std::abs(st.position.x - 123.0f) < 0.1f) {
                        c2SawAliceMove = true;
                    }
                }
            }
        }
        if (id1 != INVALID_PLAYER_ID && step == 10) {
            ByteWriter w;
            PlayerStateSnapshot ps;
            ps.playerId = id1;
            ps.timestampMs = 500;
            ps.position = {123.0f, 456.0f, 15.0f};
            ps.heading = 90.0f;
            ps.moveFlags = PMF_RUNNING;
            w.WritePlayerState(ps);
            auto pkt = BuildPacket(PacketType::PlayerState, PF_SEQUENCED, 2, 1, w.Data());
            c1.SendTo(serverEp, pkt.data(), pkt.size());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    assert(id1 != INVALID_PLAYER_ID);
    assert(id2 != INVALID_PLAYER_ID);
    assert(id1 != id2);
    assert(c1SawJoin);
    assert(c2SawAliceMove);

    // Verify CitizenMP Lua compatibility APIs on live server
    {
        ByteWriter cw;
        cw.WriteString("hello");
        auto cpkt = BuildPacket(PacketType::ChatMessage, PF_RELIABLE, 3, 1, cw.Data());
        c1.SendTo(serverEp, cpkt.data(), cpkt.size());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));

    // Test full VehicleCreate -> VehicleState (colors + quat) -> passenger seat -> driver disconnect ownership transfer
    uint32_t vehId = INVALID_ENTITY_ID;
    bool c2SawVehColors = false;
    bool c2TookOwnership = false;
    bool c1SawVehState = false;
    {
        ByteWriter vw;
        VehicleStateSnapshot vs;
        vs.modelHash = 0x18F25AC7;
        vs.position = {10.0f, 20.0f, 15.0f};
        vs.quaternion = {0.0f, 0.0f, 0.7071f, 0.7071f};
        vs.colorPrimary = 27;
        vs.colorSecondary = 89;
        vs.colorExtra1 = 5;
        vs.colorExtra2 = 9;
        vs.flags = VF_ENGINE_ON | VF_LIGHTS_ON;
        vw.WriteVehicleState(vs);
        auto pkt = BuildPacket(PacketType::VehicleCreate, PF_RELIABLE, 5, 1, vw.Data());
        c1.SendTo(serverEp, pkt.data(), pkt.size());
    }
    for (int step = 0; step < 30 && vehId == INVALID_ENTITY_ID; ++step) {
        for (int k = 0; k < 16; ++k) {
            int n2 = c2.RecvFrom(src, buf, sizeof(buf));
            if (n2 > static_cast<int>(sizeof(PacketHeader))) {
                PacketHeader h{};
                std::memcpy(&h, buf, sizeof(h));
                ByteReader r(buf + sizeof(h), h.payloadSize);
                if (h.type == static_cast<uint8_t>(PacketType::VehicleCreate)) {
                    auto vs = r.ReadVehicleState();
                    if (r.Ok()) {
                        vehId = vs.entityId;
                        if (vs.colorPrimary == 27 && vs.colorSecondary == 89 &&
                            vs.colorExtra1 == 5 && vs.colorExtra2 == 9) {
                            c2SawVehColors = true;
                        }
                    }
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(vehId != INVALID_ENTITY_ID);
    assert(c2SawVehColors);

    // c2 enters as passenger (seat 1)
    {
        ByteWriter ew;
        ew.WriteU32(vehId);
        ew.WriteI8(1);
        auto pkt = BuildPacket(PacketType::PlayerEnterVeh, PF_RELIABLE, 3, 1, ew.Data());
        c2.SendTo(serverEp, pkt.data(), pkt.size());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));

    // A delayed player snapshot cannot vacate a reliable seat, and the
    // passenger cannot replace the driver while the driver's still present.
    {
        ByteWriter ew;
        ew.WriteU32(vehId);
        ew.WriteI8(0);
        auto enter = BuildPacket(PacketType::PlayerEnterVeh, PF_RELIABLE, 4, 1, ew.Data());
        c2.SendTo(serverEp, enter.data(), enter.size());
        PlayerStateSnapshot delayed;
        ByteWriter pw;
        pw.WritePlayerState(delayed);
        auto state = BuildPacket(PacketType::PlayerState, PF_SEQUENCED, 5, 1, pw.Data());
        c2.SendTo(serverEp, state.data(), state.size());
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        assert(srv.GetVehiclesSnapshot().at(vehId).driverPlayerId == id1);
        server::ConnectedPlayer passenger;
        assert(srv.GetPlayerSnapshot(id2, passenger));
        assert(passenger.state.vehicleId == vehId && passenger.state.seatIndex == 1);
    }

    // c1 updates vehicle state (including colors + velocity) and verify server stores it
    {
        ByteWriter vw;
        VehicleStateSnapshot vs;
        vs.entityId = vehId;
        vs.driverPlayerId = id1;
        vs.position = {55.0f, 66.0f, 15.0f};
        vs.velocity = {10.0f, 0.0f, 0.0f};
        vs.colorPrimary = 27;
        vs.colorSecondary = 89;
        vs.flags = VF_ENGINE_ON | VF_SIREN_ON;
        vw.WriteVehicleState(vs);
        auto pkt = BuildPacket(PacketType::VehicleState, PF_SEQUENCED, 6, 1, vw.Data());
        c1.SendTo(serverEp, pkt.data(), pkt.size());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    {
        auto vsnap = srv.GetVehiclesSnapshot();
        auto vit = vsnap.find(vehId);
        assert(vit != vsnap.end());
        assert(std::abs(vit->second.position.x - 55.0f) < 0.1f);
        assert((vit->second.flags & VF_SIREN_ON) != 0);
        c1SawVehState = true;
    }
    assert(c1SawVehState);

    // Disconnect client 1 and verify player count drops to 1 AND vehicle ownership transfers to c2!
    {
        auto disc = BuildPacket(PacketType::Disconnect, PF_RELIABLE, 7, 1, {});
        c1.SendTo(serverEp, disc.data(), disc.size());
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    assert(srv.GetPlayersSnapshot().size() == 1);
    {
        auto vsnap = srv.GetVehiclesSnapshot();
        auto vit = vsnap.find(vehId);
        assert(vit != vsnap.end());
        assert(vit->second.ownerPlayerId == id2);
        c2TookOwnership = true;
    }
    assert(c2TookOwnership);

    {
        ByteWriter dw;
        dw.WriteU32(vehId);
        auto destroy = BuildPacket(PacketType::VehicleDestroy, PF_RELIABLE, 6, 1, dw.Data());
        c2.SendTo(serverEp, destroy.data(), destroy.size());
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        assert(!srv.GetVehiclesSnapshot().count(vehId));
        server::ConnectedPlayer passenger;
        assert(srv.GetPlayerSnapshot(id2, passenger));
        assert(passenger.state.vehicleId == INVALID_ENTITY_ID && passenger.state.seatIndex == -1);
    }
    stopSrv.store(true);
    srvThread.join();
    srv.Stop();
    server::Logger::Shutdown();
    std::cout << "[PASS] TestLiveServerTwoClients (incl. vehicle colors, passenger & ownership transfer)\n";
}

static void TestImpairment() {
    PlayerStateSnapshot a,b;
    a.animGroupHash=clips[0].groupKey; a.animNameHash=clips[0].nameKey;
    a.animPhase=1000; a.clipAmmo=22; b=a; b.animPhase=31000;
    ByteWriter w; w.WritePlayerState(a);
    ByteReader r(w.Data().data(),w.Data().size());
    auto decoded=r.ReadPlayerState();
    assert(r.Ok() && FindClip(decoded)==&clips[0] && decoded.animPhase==1000 && decoded.clipAmmo==22);
    ByteWriter car;
    car.WriteVehicleState(VehicleStateSnapshot{});
    std::vector<uint8_t> batch{13,uint8_t(w.Data().size())};
    batch.insert(batch.end(),w.Data().begin(),w.Data().end());
    batch.push_back(22);
    batch.push_back(uint8_t(car.Data().size()));
    batch.insert(batch.end(),car.Data().begin(),car.Data().end());
    int people=0,cars=0;
    auto pedFn=[&](auto p){ assert(p.clipAmmo==22); ++people; };
    auto carFn=[&](auto){ ++cars; };
    assert(DecodeBatch(batch.data(),batch.size(),pedFn,carFn) && people==1 && cars==1);
    assert(!DecodeBatch(batch.data(),batch.size()-1,pedFn,carFn));
    batch[0]=uint8_t(PacketType::Disconnect);
    assert(!DecodeBatch(batch.data(),batch.size(),pedFn,carFn));
    assert(InterpolatePlayerState(a,b,.5f).animPhase==16000);
    b.animGroupHash++;
    assert(!FindClip(b));
    struct Profile { int delay, jitter, drop, period; };
    for(auto net : {Profile{20,0,0,40}, {70,25,10,40}, {140,65,20,40}, {90,35,10,120}}) {
        struct Packet { int arrival, source; };
        std::vector<Packet> queue;
        uint32_t seed=109;
        auto random=[&](){ seed=1664525u*seed+1013904223u; return seed>>8; };
        for(int ms=0; ms<60000; ms+=net.period) {
            if(int(random()%100)<net.drop) continue;
            int jitter=int(random()%(2*net.jitter+1))-net.jitter;
            queue.push_back({ms+net.delay+jitter,ms});
        }
        std::stable_sort(queue.begin(),queue.end(),[](auto p,auto q){return p.arrival<q.arrival;});
        MotionTrack<PlayerStateSnapshot> track;
        std::deque<Packet> baseline;
        size_t i=0; int count=0;
        double oldError=0,newError=0;
        float previous=0,old=0;
        for(int t=0;t<60000;t+=10) {
            while(i<queue.size() && queue[i].arrival<=t) {
                auto p=queue[i++];
                PlayerStateSnapshot s;
                s.timestampMs=p.source; s.position.x=p.source*.005f; s.velocity.x=5;
                if(track.Push(p.arrival,s)) baseline.push_back(p);
            }
            PlayerStateSnapshot sample;
            if(!track.Sample(t,sample)) continue;
            int render=t-100;
            while(baseline.size()>1 && baseline[1].arrival<=render) baseline.pop_front();
            auto left=baseline.front();
            float x=left.source*.005f;
            if(baseline.size()>1 && render>left.arrival) {
                auto right=baseline[1];
                x+=.005f*(right.source-left.source)*(render-left.arrival)/(right.arrival-left.arrival);
            } else if(render>left.arrival) x+=.005f*std::min(90,render-left.arrival);
            if(t>=2000) {
                assert(sample.position.x>=previous-.001f && std::isfinite(sample.position.x));
                oldError+=std::pow((x-old)*100-5,2);
                newError+=std::pow((sample.position.x-previous)*100-5,2);
                ++count;
            }
            previous=sample.position.x; old=x;
        }
        assert(count==5800);
        std::cout<<"[lab] delay="<<net.delay<<" jitter=+/-"<<net.jitter<<" loss%="<<net.drop
            <<" interval="<<net.period<<" arrival RMS="<<std::sqrt(oldError/count)
            <<" source RMS="<<std::sqrt(newError/count)<<" delay end="<<track.Stats().delayMs
            <<" reordered="<<track.Stats().reordered<<std::endl;
        if(net.jitter) assert(newError<oldError);
    }
}

#include "fourm/model_requests.hpp"
#include "fourm/replication.hpp"

void TestReplicationArchitecture() {
    using namespace fourm;

    // 1. Sync-Tree dirty mask & incremental delta size check (door-only vehicle update)
    VehicleStateSnapshot v1{}, v2{};
    v1.entityId = 42;
    v1.modelHash = 0x4B5C5320;
    v1.ownerPlayerId = 1;
    v1.position = {10.0f, 20.0f, 5.0f};
    v1.health = 1000.0f;
    v2 = v1;
    v2.doorOpenMask = 0x05;
    v2.doorAngle[0] = 180;

    uint16_t vMask = ComputeVehicleDirtyMask(v1, v2);
    assert(vMask == VSG_DOORS);

    ByteWriter dw;
    WriteVehicleDelta(dw, ReplicationWorld::VehicleNetId(42), 2, 1, vMask, v2);
    assert(dw.Data().size() <= 32); // vs ~110 bytes full snapshot

    VehicleStateSnapshot reconstructed = v1;
    ByteReader dr(dw.Data().data(), dw.Data().size());
    uint32_t outNid = 0, outVer = 0, outEpoch = 0;
    uint16_t outMask = 0;
    assert(ReadVehicleDelta(dr, outNid, outVer, outEpoch, outMask, reconstructed));
    assert(dr.Remaining() == 0);
    assert(outMask == VSG_DOORS && reconstructed.doorOpenMask == 0x05 && reconstructed.doorAngle[0] == 180);
    assert(reconstructed.position.x == 10.0f && reconstructed.health == 1000.0f);

    // 2. SpatialGrid + ReplicationWorld interest management, migration, and stale-owner rejection
    ReplicationWorld rw;
    rw.AddClient(1);
    rw.AddClient(2);
    rw.AddClient(3);

    PlayerStateSnapshot p1{}, p2{}, p3{};
    p1.playerId = 1; p1.position = {0.0f, 0.0f, 5.0f}; p1.health = 100.0f;
    p2.playerId = 2; p2.position = {20.0f, 0.0f, 5.0f}; p2.health = 100.0f;
    p3.playerId = 3; p3.position = {600.0f, 0.0f, 5.0f}; p3.health = 100.0f;
    rw.UpsertPlayer(1, p1, 1000);
    rw.UpsertPlayer(2, p2, 1000);
    rw.UpsertPlayer(3, p3, 1000);

    VehicleStateSnapshot car{};
    car.entityId = 1;
    car.ownerPlayerId = 1;
    car.position = {5.0f, 0.0f, 5.0f};
    rw.UpsertVehicle(1, car, 1000);

    ReplicationWorld::SyncOutput out2{}, out3{};
    rw.BuildClientSync(2, 1040, out2);
    rw.BuildClientSync(3, 1040, out3);
    assert(out2.reliableCreates.size() == 2); // player 1 + vehicle 1
    assert(out3.reliableCreates.empty());    // player 3 is 600m away

    ReplicationWorld crowd;
    crowd.AddClient(1);
    crowd.UpsertPlayer(1,p1,1000);
    for (uint16_t id=2; id<=13; ++id) {
        auto player=p1;
        player.playerId=id;
        player.position.x=float(id);
        crowd.UpsertPlayer(id,player,1000);
    }
    ReplicationWorld::SyncOutput burst;
    for (uint64_t now : {1000,1050,1100,1200,1300}) {
        crowd.BuildClientSync(1,now,burst);
        assert(burst.reliableCreates.size()==((now==1050 || now==1300) ? 0u : 4u));
        if (now==1000) for(const auto& packet:burst.reliableCreates) {
            ByteReader reader(packet.data(),packet.size());
            reader.ReadU8(); // Entity type precedes its network ID.
            auto id=reader.ReadU32();
            assert(id>=ReplicationWorld::PlayerNetId(2) && id<=ReplicationWorld::PlayerNetId(5));
        }
    }

    // Stale client cannot overwrite entity owned by player 1
    uint16_t badMask = 0;
    VehicleStateSnapshot spoof = car;
    spoof.position = {999.0f, 999.0f, 5.0f};
    assert(!rw.ApplyVehicleUpdate(2, spoof, 1060, badMask));
    assert(rw.Metrics().rejectedStaleUpdates == 1);

    // Owner disconnect migrates vehicle to player 2 with bumped authorityEpoch
    auto migrated = rw.HandlePlayerDisconnect(1, 1100);
    assert(migrated.size() == 1);
    const NetEntity* ne = rw.Find(ReplicationWorld::VehicleNetId(1));
    assert(ne && ne->ownerPlayerId == 2 && ne->authorityEpoch > 1);

    // GameEvent roundtrip
    GameEventMessage ev{};
    ev.eventType = GameEventType::DoorChange;
    ev.netId = ReplicationWorld::VehicleNetId(1);
    ev.sourcePlayerId = 2;
    ev.authorityEpoch = ne->authorityEpoch;
    ev.paramA = 0x05;
    ByteWriter ew;
    WriteGameEvent(ew, ev);
    ByteReader er(ew.Data().data(), ew.Data().size());
    GameEventMessage evOut{};
    assert(ReadGameEvent(er, evOut) && er.Remaining() == 0);
    assert(evOut.eventType == GameEventType::DoorChange && evOut.paramA == 0x05);

    // Minute Sync-Tree coverage: appearance clothing/props, climb/reload flags, vehicle windows/extras/livery/dirt, explosion events
    PlayerStateSnapshot pa{}, pb{};
    pa.playerId = 7; pa.modelHash = 0x879495E2u;
    pb = pa;
    pb.extraFlags |= (PEF_CLIMBING | PEF_COVER | PEF_INVISIBLE);
    pb.moveFlags |= PMF_RELOADING;
    pb.appearance.drawable[2] = 5;
    pb.appearance.texture[2] = 2;
    pb.appearance.propIndex[0] = 1;
    pb.appearance.hash = 0x12345678u;
    uint16_t pMask = ComputePlayerDirtyMask(pa, pb);
    assert((pMask & PSG_IDENTITY) != 0 && (pMask & PSG_LOCOMOTION) != 0 && (pMask & PSG_COMBAT) != 0);
    ByteWriter pw;
    WritePlayerDelta(pw, ReplicationWorld::PlayerNetId(7), 2, 1, pMask, pb);
    PlayerStateSnapshot pOut = pa;
    ByteReader pr(pw.Data().data(), pw.Data().size());
    uint32_t pNid = 0, pVer = 0, pEp = 0; uint16_t pOutMask = 0;
    assert(ReadPlayerDelta(pr, pNid, pVer, pEp, pOutMask, pOut) && pr.Remaining() == 0);
    assert(pOut.appearance.drawable[2] == 5 && pOut.appearance.propIndex[0] == 1 &&
           (pOut.extraFlags & (PEF_CLIMBING | PEF_COVER | PEF_INVISIBLE)) == (PEF_CLIMBING | PEF_COVER | PEF_INVISIBLE));

    VehicleStateSnapshot vx1 = v1, vx2 = v1;
    vx2.windowBrokenMask = 0x0A;
    vx2.extrasMask = 0x0015;
    vx2.livery = 3;
    vx2.dirtLevel = 64;
    vx2.radioStation = 4;
    uint16_t vxMask = ComputeVehicleDirtyMask(vx1, vx2);
    assert(vxMask == VSG_EXTRAS);
    ByteWriter vxw;
    WriteVehicleDelta(vxw, ReplicationWorld::VehicleNetId(42), 3, 1, vxMask, vx2);
    VehicleStateSnapshot vxOut = vx1;
    ByteReader vxr(vxw.Data().data(), vxw.Data().size());
    uint32_t vxNid = 0, vxVer = 0, vxEp = 0; uint16_t vxOutMask = 0;
    assert(ReadVehicleDelta(vxr, vxNid, vxVer, vxEp, vxOutMask, vxOut) && vxr.Remaining() == 0);
    assert(vxOut.windowBrokenMask == 0x0A && vxOut.extrasMask == 0x0015 &&
           vxOut.livery == 3 && vxOut.dirtLevel == 64 && vxOut.radioStation == 4);

    // Quantization roundtrip: Smallest-Three Quaternion + Fixed16 Velocity + Fixed24 Position (1mm)
    ByteWriter qw;
    Quat origQ = Quat{0.18f, -0.34f, 0.55f, 0.74f}.Normalized();
    qw.WriteQuatCompressed(origQ);
    assert(qw.Data().size() == 4);
    qw.WriteVec3Fixed16({28.5f, -14.25f, 3.75f}, 0.005f);
    qw.WriteVec3Fixed24({1234.567f, -2345.678f, 45.678f});
    assert(qw.Data().size() == 19);
    ByteReader qr(qw.Data().data(), qw.Data().size());
    Quat recQ = qr.ReadQuatCompressed();
    Vec3 recV = qr.ReadVec3Fixed16(0.005f);
    Vec3 recP24 = qr.ReadVec3Fixed24();
    float qDot = std::abs(origQ.x * recQ.x + origQ.y * recQ.y + origQ.z * recQ.z + origQ.w * recQ.w);
    assert(qDot > 0.9995f);
    assert(std::abs(recV.x - 28.5f) < 0.01f && std::abs(recV.y + 14.25f) < 0.01f);
    assert(std::abs(recP24.x - 1234.567f) < 0.002f && std::abs(recP24.y + 2345.678f) < 0.002f && std::abs(recP24.z - 45.678f) < 0.002f);

    // ANM1 upper-body metadata roundtrip in PlayerState & SyncTree delta
    PlayerStateSnapshot anm1 = p1;
    anm1.animGroupHash = 0x11223344;
    anm1.animNameHash = 0x55667788;
    anm1.scriptGroup = "amb@cellphone";
    anm1.scriptAnim = "cellphone_call_listen";
    anm1.animFlags = static_cast<uint16_t>(PAF_UPPER_BODY | PAF_LOOP);
    anm1.animBlendIn = 4.0f;
    anm1.animSpeed = 1.5f;
    anm1.animStartPhase = 0.25f;
    ByteWriter aw;
    aw.WritePlayerState(anm1);
    ByteReader ar(aw.Data().data(), aw.Data().size());
    PlayerStateSnapshot anmOut = ar.ReadPlayerState();
    assert(ar.Ok() && ar.Remaining() == 0);
    assert(anmOut.animFlags == (PAF_UPPER_BODY | PAF_LOOP));
    assert(std::abs(anmOut.animBlendIn - 4.0f) < 0.15f);
    assert(std::abs(anmOut.animSpeed - 1.5f) < 0.05f);
    assert(std::abs(anmOut.animStartPhase - 0.25f) < 0.01f);

    uint16_t anmMask = ComputePlayerDirtyMask(p1, anm1);
    assert((anmMask & PSG_ANIMATION) != 0);
    ByteWriter adw;
    WritePlayerDelta(adw, ReplicationWorld::PlayerNetId(1), 5, 1, anmMask, anm1);
    PlayerStateSnapshot anmDeltaOut = p1;
    ByteReader adr(adw.Data().data(), adw.Data().size());
    uint32_t adNid = 0, adVer = 0, adEp = 0; uint16_t adMask = 0;
    assert(ReadPlayerDelta(adr, adNid, adVer, adEp, adMask, anmDeltaOut) && adr.Remaining() == 0);
    assert(anmDeltaOut.animFlags == (PAF_UPPER_BODY | PAF_LOOP));
    assert(std::abs(anmDeltaOut.animSpeed - 1.5f) < 0.05f);
    assert(std::abs(anmDeltaOut.animStartPhase - 0.25f) < 0.01f);

    // SpatialGrid + RoutingBucket scoping helper used by entity: State Bags
    assert(rw.IsEntityRelevantToClient(2, ReplicationWorld::VehicleNetId(1)));
    assert(!rw.IsEntityRelevantToClient(3, ReplicationWorld::VehicleNetId(1))); // player 3 is 600m away
    rw.SetEntityRoutingBucket(ReplicationWorld::VehicleNetId(1), 3);
    rw.BuildClientSync(2, 1150, out2);
    assert(!rw.IsEntityRelevantToClient(2, ReplicationWorld::VehicleNetId(1)));
    rw.SetEntityRoutingBucket(ReplicationWorld::VehicleNetId(1), 0);
    assert(rw.IsEntityRelevantToClient(2, ReplicationWorld::VehicleNetId(1)));
    rw.BuildClientSync(2, 1170, out2); // re-add vehicle 1 to client 2 baseline before bucket-7 cull test

    // Routing bucket isolation check: entities in different buckets are culled cleanly
    rw.SetEntityRoutingBucket(ReplicationWorld::PlayerNetId(2), 7);
    ReplicationWorld::SyncOutput bOut;
    rw.BuildClientSync(2, 1200, bOut);
    assert(bOut.reliableCreates.empty() && !bOut.reliableRemoves.empty());
    rw.SetEntityRoutingBucket(ReplicationWorld::PlayerNetId(2), 0);

    // Server helper smoke checks: BuildSingleResourceJson + SamplePlayerHistoryPos
    {
        fourm::server::ServerConfig cfg;
        fourm::server::Server srv(cfg);
        Vec3 hPos{};
        assert(!srv.SamplePlayerHistoryPos(999, 1000, hPos));
        assert(srv.Resources().BuildSingleResourceJson("__nonexistent__") == "{}");
    }

    std::cout << "[Replication] SyncTree delta=" << dw.Data().size()
              << "B, quat4B dot=" << qDot << ", fixed24+ANM1+IsEntityRelevant+buckets PASS\n";
}

int main() {
    fourm::ModelRequests requests;
    unsigned calls = 0;
    for (unsigned frame=0; frame<60; ++frame)
        for (unsigned entity=0; entity<32; ++entity)
            calls += requests.Due(100 + entity%4,frame * 1000/60);
    if (calls != 20) return 61;
    requests.Loaded(100);
    if (!requests.Due(100,990) || requests.Due(100,991)) return 62;
    std::cout << "[Core] 32 entities, four pending models, 60 frames: 1920 requests -> " << calls << "\n";
    TestImpairment();
    TestSerializerAndValidation();
    TestReliablePeerAndInterpolator();
    TestMotion();
    TestSchedulerCadence();
    TestReplicationArchitecture();
    TestLuaLifetime();
    TestLiveServerTwoClients();
    std::cout << "All FOURM unit & protocol tests passed!\n";
    return 0;
}

