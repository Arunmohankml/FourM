#include "fourm_client/client_network.hpp"
#include "fourm/serializer.hpp"
#include "nlohmann/json.hpp"
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <cstring>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fourm::client {

namespace {

bool HttpGetToBytes(const std::string& host, uint16_t port, const std::string& path, std::string& outBody) {
    outBody.clear();
    if (host.empty() || port == 0 || path.empty()) return false;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) return false;
    SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == INVALID_SOCKET) {
        freeaddrinfo(res);
        return false;
    }
    DWORD timeoutMs = 4000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    if (connect(s, res->ai_addr, static_cast<int>(res->ai_addrlen)) != 0) {
        closesocket(s);
        freeaddrinfo(res);
        return false;
    }
    freeaddrinfo(res);
    std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host + "\r\nConnection: close\r\n\r\n";
    send(s, req.data(), static_cast<int>(req.size()), 0);
    std::string resp;
    char buf[4096];
    int n = 0;
    while ((n = recv(s, buf, sizeof(buf), 0)) > 0) {
        resp.append(buf, buf + n);
        if (resp.size() > 32 * 1024 * 1024) break;
    }
    closesocket(s);
    size_t hdrEnd = resp.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) return false;
    if (resp.compare(0, 12, "HTTP/1.1 200") != 0 && resp.compare(0, 12, "HTTP/1.0 200") != 0) return false;
    outBody = resp.substr(hdrEnd + 4);
    return true;
}

void SyncHotReloadFiles(const std::string& host, uint16_t port, const std::string& cacheDir,
                        const std::string& resName, const std::string& manifestJson) {
    namespace fs = std::filesystem;
    if (cacheDir.empty() || resName.empty() || port == 0) return;
    nlohmann::json resObj = nlohmann::json::parse(manifestJson, nullptr, false);
    if (resObj.is_discarded() || !resObj.is_object() || !resObj.contains("files")) return;
    fs::path root(cacheDir);
    for (const auto& fObj : resObj["files"]) {
        std::string rel = fObj.value("path", "");
        if (rel.empty() || rel.find("..") != std::string::npos) continue;
        std::string urlPath = "/files/" + resName + "/" + rel;
        for (char& c : urlPath) if (c == '\\') c = '/';
        std::string bytes;
        if (HttpGetToBytes(host, port, urlPath, bytes)) {
            fs::path outPath = root / resName / rel;
            std::error_code ec;
            fs::create_directories(outPath.parent_path(), ec);
            std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) ofs.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
    }
    // Update resources_manifest.json on disk so later inspections stay consistent
    fs::path manifestPath = root / "resources_manifest.json";
    nlohmann::json arr = nlohmann::json::array();
    if (fs::exists(manifestPath)) {
        std::ifstream ifs(manifestPath);
        nlohmann::json existing = nlohmann::json::parse(ifs, nullptr, false);
        if (existing.is_array()) arr = std::move(existing);
    }
    bool replaced = false;
    for (auto& item : arr) {
        if (item.is_object() && item.value("name", "") == resName) {
            item = resObj;
            replaced = true;
            break;
        }
    }
    if (!replaced) arr.push_back(resObj);
    std::ofstream mfs(manifestPath, std::ios::binary | std::ios::trunc);
    if (mfs.is_open()) mfs << arr.dump(2);
}

} // namespace

ClientNetwork::ClientNetwork(GTAIVAdapter& adapter) : adapter_(adapter), lua_(adapter) {
    adapter_.SetChatSubmitCallback([this](const std::string& text) {
        if (!text.empty() && text[0] == '/') {
            std::string lower = text;
            for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            std::lock_guard<std::mutex> qlk(luaQueueMutex_);
            pendingClientCommands_.push_back(text);
            if (lower == "/netgraph" || lower == "/resmon") return;
        }
        SendChat(text);
    });
    adapter_.SetConsoleCommandCallback([this](const std::string& cmdLine) {
        std::lock_guard lock(outboundMutex_);
        commands_.push_back(cmdLine);
    });
    lua_.SetSendServerEventCallback([this](const std::string& name, const std::string& jsonArgs) {
        if (!connected_.load()) return;
        ByteWriter w;
        if (!w.WriteString(name, 128) || !w.WriteString(jsonArgs, 1300) || w.Data().size() > MAX_PACKET_SIZE - sizeof(PacketHeader)) {
            GTAIVAdapter::Log("[Net] Oversized Lua event: " + name);
            return;
        }
        QueueReliable(PacketType::NetEvent, w.Data());
    });
    lua_.SetSendStateBagCallback([this](const std::string& bagName, const std::string& key, const std::string& valJson, bool) {
        if (!connected_.load()) return;
        ByteWriter w;
        if (!w.WriteString(bagName, 64) || !w.WriteString(key, 64) || !w.WriteString(valJson, 2048)) return;
        QueueReliable(PacketType::StateBagUpdate, w.Data());
    });
    lua_.SetRoutingBucketQueryCallback([this]() { return localRoutingBucket_.load(); });
    adapter_.SetGameTickCallback([this]() { TickLuaOnGameThread(); });
}

ClientNetwork::~ClientNetwork() {
    Disconnect();
}

bool ClientNetwork::Connect(const std::string& host, uint16_t port, const std::string& playerName, const std::string& password) {
    Disconnect();
    if (playerName.empty() || playerName.size() > 64 || password.size() > 64 || !port) {
        GTAIVAdapter::Log("[Net] Invalid connection settings");
        return false;
    }
    if (!UdpSocket::InitPlatform()) {
        GTAIVAdapter::Log("[Net] ERROR: WSAStartup failed");
        return false;
    }
    platformReady_ = true;
    if (!Endpoint::FromHostPort(host, port, serverEp_)) {
        Disconnect();
        GTAIVAdapter::Log("[Net] ERROR: Could not resolve " + host + ":" + std::to_string(port));
        return false;
    }
    if (!socket_.Open(0, true)) {
        Disconnect();
        GTAIVAdapter::Log("[Net] ERROR: Failed to open UDP socket");
        return false;
    }

    playerName_ = playerName;
    password_ = password;
    handshakeSent_ = false;
    sentInitialSpawn_ = false;
    lastSentVehicleId_ = INVALID_ENTITY_ID;
    pendingBindCarHandle_ = 0;
    connected_.store(false);
    discord_.Close();
    lastRecvMs_ = UdpSocket::NowMs();

    ByteWriter w;
    w.WriteString(playerName_, 64);
    w.WriteString(password_, 64);
    w.WriteString(adapter_.GetGameVersionString(), 32);
    SendReliable(PacketType::HandshakeReq, w.Data());
    handshakeSent_ = true;
    GTAIVAdapter::Log("[Net] Sent HandshakeReq to " + serverEp_.ToString() + " as '" + playerName_ + "'");
    return true;
}

void ClientNetwork::Disconnect() {
    if (connected_.load()) {
        SendReliable(PacketType::Disconnect, {});
    }
    connected_.store(false);
    discord_.Close();
    socket_.Close();
    if (platformReady_) UdpSocket::ShutdownPlatform();
    platformReady_ = false;
    peer_ = {};
    bytesIn_ = bytesOut_ = lastStatsMs_ = 0;
    sentStates_ = 0;
    { std::lock_guard lock(outboundMutex_); outbound_.clear(); }
    {
        std::lock_guard lock(luaQueueMutex_);
        pendingNetEvents_.clear();
        pendingStateBags_.clear();
        pendingWorldMotions_.clear();
        pendingLoadResources_ = false;
        resetLua_ = true;
    }
    localRoutingBucket_.store(0);
    {
        std::lock_guard lock(mutex_);
        for (const auto& [id, _] : remotePlayers_) adapter_.RemoveRemotePlayer(id);
        for (const auto& [id, _] : remoteVehicles_) adapter_.RemoveNetworkVehicle(id);
        remotePlayers_.clear();
        remoteVehicles_.clear();
        cloneStates_.clear();
        pendingBaselineAcks_.clear();
    }
}

void ClientNetwork::SendReliable(PacketType type, const std::vector<uint8_t>& payload) {
    uint16_t seq = peer_.NextSendSeq();
    uint8_t flags = PF_RELIABLE;
    if (type == PacketType::HandshakeReq) flags |= PF_BATCH | PF_REPLICATION;
    if (type == PacketType::HandshakeReq || peer_.Ordered()) flags |= PF_ORDERED;
    auto pkt = BuildPacket(type, flags, seq, peer_.LastRemoteSeq(), payload);
    peer_.TrackOutgoingReliable(seq, pkt, UdpSocket::NowMs());
    if (socket_.SendTo(serverEp_, pkt.data(), pkt.size())) bytesOut_ += pkt.size();
}

void ClientNetwork::SendUnreliable(PacketType type, const std::vector<uint8_t>& payload) {
    uint16_t seq = peer_.NextSnapshotSeq();
    auto pkt = BuildPacket(type, PF_SEQUENCED, seq, peer_.LastRemoteSeq(), payload);
    if (socket_.SendTo(serverEp_, pkt.data(), pkt.size())) bytesOut_ += pkt.size();
}

void ClientNetwork::SendChat(const std::string& text) {
    if (!connected_.load() || text.empty()) return;
    ByteWriter w;
    w.WriteString(text, 256);
    QueueReliable(PacketType::ChatMessage, w.Data());
}

void ClientNetwork::QueueReliable(PacketType type, const std::vector<uint8_t>& payload) {
    std::lock_guard lock(outboundMutex_);
    if (connected_.load()) outbound_.emplace_back(type, payload);
}

void ClientNetwork::HandleConsoleCommand(const std::string& cmdLine) {
    std::istringstream iss(cmdLine);
    std::string cmd;
    iss >> cmd;
    if (cmd == "help") {
        adapter_.PushConsoleLog("Commands: help, status, reconnect, connect <ip:port>, disconnect, clear, quit");
    } else if (cmd == "status") {
        adapter_.PushConsoleLog("Connected=" + std::string(connected_.load() ? "true" : "false") +
            " ID=" + std::to_string(localPlayerId_) + " Server=" + serverEp_.ToString() +
            " GTA=" + adapter_.GetGameVersionString());
    } else if (cmd == "disconnect") {
        Disconnect();
        adapter_.PushConsoleLog("Disconnected from server.");
    } else if (cmd == "reconnect") {
        std::string ep = serverEp_.ToString();
        auto colon = ep.rfind(':');
        if (colon != std::string::npos) {
            std::string h = ep.substr(0, colon);
            uint16_t p = static_cast<uint16_t>(std::stoi(ep.substr(colon + 1)));
            Connect(h, p, playerName_, password_);
            adapter_.PushConsoleLog("Reconnecting to " + ep + "...");
        }
    } else if (cmd == "connect") {
        std::string addr;
        iss >> addr;
        auto colon = addr.rfind(':');
        std::string h = (colon != std::string::npos) ? addr.substr(0, colon) : addr;
        uint16_t p = DEFAULT_PORT;
        if (colon != std::string::npos) {
            const char* end = addr.data() + addr.size();
            auto parsed = std::from_chars(addr.data() + colon + 1, end, p);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !p) {
                adapter_.PushConsoleLog("Invalid port");
                return;
            }
        }
        if (!h.empty()) {
            Connect(h, p, playerName_.empty() ? "Player" : playerName_, password_);
            adapter_.PushConsoleLog("Connecting to " + h + ":" + std::to_string(p) + "...");
        }
    } else if (cmd == "quit" || cmd == "exit") {
        Disconnect();
        TerminateProcess(GetCurrentProcess(), 0);
    } else {
        adapter_.PushConsoleLog("Unknown command: " + cmd + " (type 'help')");
    }
}

void ClientNetwork::Tick() {
    decltype(commands_) commands;
    { std::lock_guard lock(outboundMutex_); commands.swap(commands_); }
    for (const auto& line : commands) HandleConsoleCommand(line);
    if (!socket_.IsOpen()) return;
    uint64_t nowMs = UdpSocket::NowMs();

    ProcessIncoming(nowMs);
    if (!socket_.IsOpen()) return;
    if (peer_.Failed() || nowMs - lastRecvMs_ > 15000) {
        adapter_.PushNotification("Server connection timed out");
        Disconnect();
        return;
    }
    decltype(outbound_) pending;
    { std::lock_guard lock(outboundMutex_); pending.swap(outbound_); }
    for (auto& [type, body] : pending) {
        if (connected_.load()) SendReliable(type, body);
    }

    if (nowMs - lastRetransmitMs_ >= 40) {
        lastRetransmitMs_ = nowMs;
        for (const auto& pkt : peer_.CollectRetransmits(nowMs, 120)) {
            if (socket_.SendTo(serverEp_, pkt.data(), pkt.size())) bytesOut_ += pkt.size();
        }
    }



    if (!connected_.load()) return;

    if (nowMs - lastHeartbeatMs_ >= 2000) {
        lastHeartbeatMs_ = nowMs;
        SendUnreliable(PacketType::Heartbeat, {});
    }

    if (nowMs - lastBaselineAckMs_ >= 120) {
        lastBaselineAckMs_ = nowMs;
        std::vector<std::pair<uint32_t, uint32_t>> acks;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!pendingBaselineAcks_.empty()) {
                acks.reserve(pendingBaselineAcks_.size());
                for (const auto& [nid, ver] : pendingBaselineAcks_) {
                    acks.emplace_back(nid, ver);
                }
                pendingBaselineAcks_.clear();
            }
        }
        if (!acks.empty()) {
            ByteWriter aw;
            uint16_t count = static_cast<uint16_t>(std::min<size_t>(acks.size(), 120));
            aw.WriteU16(count);
            for (uint16_t i = 0; i < count; ++i) {
                aw.WriteU32(acks[i].first);
                aw.WriteU32(acks[i].second);
            }
            SendUnreliable(PacketType::BaselineAck, aw.Data());
        }
    }

    // Emit weapon fire events immediately
    {
        Vec3 muzzle{}, target{};
        uint32_t wHash = 0;
        while (adapter_.ConsumeLocalShot(muzzle, target, wHash)) {
            ByteWriter w;
            w.WriteVec3(muzzle);
            w.WriteVec3(target);
            w.WriteU32(wHash);
            SendReliable(PacketType::WeaponFire, w.Data());
        }
    }

    // Emit confirmed attacker-side impacts (car ram / melee / bullet)
    {
        GTAIVAdapter::LocalImpactReport imp{};
        while (adapter_.ConsumeLocalImpact(imp)) {
            ByteWriter dw;
            dw.WriteU16(imp.victimId);
            dw.WriteF32(imp.damage);
            dw.WriteU32(imp.weaponHash);
            dw.WriteU8(imp.hitKind);
            dw.WriteVec3(imp.impulse);
            SendReliable(PacketType::PlayerDamage, dw.Data());
        }
    }
    {
        GTAIVAdapter::LocalExplosionReport exp{};
        while (adapter_.ConsumeLocalExplosion(exp)) {
            GameEventMessage ev{};
            ev.eventType = GameEventType::Explosion;
            ev.netId = ReplicationWorld::PlayerNetId(localPlayerId_);
            ev.sourcePlayerId = localPlayerId_;
            ev.paramA = exp.expType;
            ev.valueA = exp.radius;
            ev.vecA = exp.position;
            ByteWriter ew;
            WriteGameEvent(ew, ev);
            QueueReliable(PacketType::GameEvent, ew.Data());
        }
        GTAIVAdapter::LocalVehDamageReport vd{};
        while (adapter_.ConsumeLocalVehDamage(vd)) {
            GameEventMessage ev{};
            ev.eventType = GameEventType::VehicleDamage;
            ev.netId = ReplicationWorld::VehicleNetId(vd.vehNetId);
            ev.sourcePlayerId = localPlayerId_;
            ev.valueA = vd.damage;
            ev.vecA = vd.offset;
            ByteWriter ew;
            WriteGameEvent(ew, ev);
            QueueReliable(PacketType::GameEvent, ew.Data());
        }
    }

    // Register local entered street vehicles on server
    {
        VehicleStateSnapshot vs{};
        uint32_t carHandle = 0;
        if (adapter_.ConsumeVehicleCreateRequest(vs, carHandle)) {
            pendingBindCarHandle_ = carHandle;
            ByteWriter w;
            w.WriteVehicleState(vs);
            SendReliable(PacketType::VehicleCreate, w.Data());
        }
    }


    static uint64_t s_lastNetLogMs = 0;
    // Adaptive outbound cadence: 25ms (40Hz) combat/driving/jumping, 50ms (20Hz) moving, 120ms (8Hz) idle
    uint32_t sendIntervalMs = 50;
    if (hasSentPlayerSnap_) {
        bool highAct = (lastSentPlayerSnap_.moveFlags & (PMF_AIMING | PMF_FIRING | PMF_MELEE | PMF_JUMPING | PMF_FALLING | PMF_RAGDOLL | PMF_RELOADING)) != 0 ||
                       (lastSentPlayerSnap_.extraFlags & (PEF_CLIMBING | PEF_DRIVEBY)) != 0 ||
                       ((lastSentPlayerSnap_.moveFlags & PMF_IN_VEHICLE) && lastSentPlayerSnap_.velocity.LengthSq() > 2.25f) ||
                       lastSentPlayerSnap_.velocity.LengthSq() > 16.0f;
        bool moving = lastSentPlayerSnap_.velocity.LengthSq() > 0.04f ||
                      (lastSentPlayerSnap_.moveFlags & (PMF_WALKING | PMF_RUNNING | PMF_SPRINTING | PMF_ENTERING_VEH | PMF_EXITING_VEH)) != 0;
        sendIntervalMs = highAct ? 25u : (moving ? 50u : 120u);
    }
    if (nowMs - lastSendStateMs_ >= sendIntervalMs) {
        lastSendStateMs_ = nowMs;
        PlayerStateSnapshot st{};
        if (adapter_.ReadLocalPlayerState(st)) {
            st.playerId = localPlayerId_;
            if (!sentInitialSpawn_) {
                sentInitialSpawn_ = true;
                ByteWriter sw;
                sw.WritePlayerState(st);
                SendReliable(PacketType::PlayerSpawn, sw.Data());
                GTAIVAdapter::Log("[Net] Sent PlayerSpawn pid=" + std::to_string(localPlayerId_) +
                                  " pos=(" + std::to_string(st.position.x) + "," +
                                  std::to_string(st.position.y) + "," + std::to_string(st.position.z) + ")");
            }
            if ((st.vehicleId == INVALID_ENTITY_ID || st.seatIndex >= 0) &&
                (st.vehicleId != lastSentVehicleId_ || (st.vehicleId != INVALID_ENTITY_ID && st.seatIndex != lastSentSeat_))) {
                lastSentSeat_ = st.seatIndex;
                if (st.vehicleId != INVALID_ENTITY_ID) {
                    ByteWriter ew;
                    ew.WriteU32(st.vehicleId);
                    ew.WriteI8(st.seatIndex);
                    SendReliable(PacketType::PlayerEnterVeh, ew.Data());
                } else {
                    SendReliable(PacketType::PlayerExitVeh, {});
                }
                lastSentVehicleId_ = st.vehicleId;
            }
            bool playerDirty = !hasSentPlayerSnap_ ||
                               ComputePlayerDirtyMask(lastSentPlayerSnap_, st) != PSG_NONE ||
                               (nowMs - lastHeartbeatStateMs_ >= 450);
            if (playerDirty) {
                ByteWriter w;
                w.WritePlayerState(st);
                SendUnreliable(PacketType::PlayerState, w.Data());
                lastSentPlayerSnap_ = st;
                hasSentPlayerSnap_ = true;
                lastHeartbeatStateMs_ = nowMs;
            }
            EmitLocalGameplayEvents(st);
            if (sentStates_ == 0) {
                GTAIVAdapter::Log("[Net] First local PlayerState sent pid=" + std::to_string(localPlayerId_) +
                                  " pos=(" + std::to_string(st.position.x) + "," +
                                  std::to_string(st.position.y) + "," + std::to_string(st.position.z) + ")");
                std::lock_guard<std::mutex> qlk(luaQueueMutex_);
                pendingLocalIdForLua_ = localPlayerId_;
                pendingLocalNameForLua_ = playerName_;
                if (!cacheDir_.empty()) {
                    pendingLoadResources_ = true;
                }
            }
            ++sentStates_;
        }
        VehicleStateSnapshot vs{};
        if (adapter_.ConsumeLocalVehicleState(vs)) {
            vs.ownerPlayerId = localPlayerId_;
            vs.driverPlayerId = localPlayerId_;
            bool vehDirty = !hasSentVehSnap_ ||
                            ComputeVehicleDirtyMask(lastSentVehSnap_, vs) != VSG_NONE ||
                            (nowMs - lastHeartbeatStateMs_ >= 450);
            if (vehDirty) {
                ByteWriter vw;
                vw.WriteVehicleState(vs);
                SendUnreliable(PacketType::VehicleState, vw.Data());
                lastSentVehSnap_ = vs;
                hasSentVehSnap_ = true;
            }
        } else {
            hasSentVehSnap_ = false;
        }
    }
    if (nowMs - s_lastNetLogMs >= 5000) {
        s_lastNetLogMs = nowMs;
        std::lock_guard<std::mutex> lock(mutex_);
        GTAIVAdapter::Log("[Net] Status: connected=1 id=" + std::to_string(localPlayerId_) +
                          " remoteCount=" + std::to_string(remotePlayers_.size()) +
                          " vehCount=" + std::to_string(remoteVehicles_.size()) +
                          " sentStates=" + std::to_string(sentStates_));
    }

    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [pid, ri] : remotePlayers_) {
        PlayerStateSnapshot state;
        if (ri.interp.Sample(nowMs, state)) adapter_.UpdateRemotePlayer(pid, state);
    }
    for (auto& [vid, rvi] : remoteVehicles_) {
        if (rvi.ownerPlayerId == localPlayerId_) continue;
        VehicleStateSnapshot state;
        if (rvi.interp.Sample(nowMs, state)) adapter_.UpdateNetworkVehicle(state);
    }
    if (nowMs >= lastStatsMs_ + 500) {
        static uint64_t s_prevTelemetryMs = 0;
        static uint64_t s_prevBytesIn = 0, s_prevBytesOut = 0;
        float winSec = s_prevTelemetryMs ? std::max(0.1f, (nowMs - s_prevTelemetryMs) * 0.001f) : 0.5f;
        GTAIVAdapter::OverlayNetTelemetry tel{};
        tel.rttMs = static_cast<uint32_t>(peer_.GetRttMs());
        tel.retries = static_cast<uint32_t>(peer_.Retries());
        tel.gaps = static_cast<uint32_t>(peer_.SequenceGaps());
        tel.rxBytesPerSec = static_cast<uint32_t>((bytesIn_ >= s_prevBytesIn ? (bytesIn_ - s_prevBytesIn) : bytesIn_) / winSec);
        tel.txBytesPerSec = static_cast<uint32_t>((bytesOut_ >= s_prevBytesOut ? (bytesOut_ - s_prevBytesOut) : bytesOut_) / winSec);
        tel.clones = static_cast<uint32_t>(cloneStates_.size());
        tel.remotePlayers = static_cast<uint32_t>(remotePlayers_.size());
        tel.remoteVehicles = static_cast<uint32_t>(remoteVehicles_.size());
        adapter_.SetNetworkTelemetry(tel);

        // Live Discord Rich Presence update (throttled internally to every 4s)
        {
            static bool s_cfgLoaded = false;
            if (!s_cfgLoaded) {
                s_cfgLoaded = true;
                std::ifstream cf("fourm_connect.json");
                if (cf.is_open()) {
                    nlohmann::json cj = nlohmann::json::parse(cf, nullptr, false);
                    if (cj.is_object()) {
                        discord_.SetEnabled(cj.value("discordRpc", true));
                        discord_.SetShowCharacterName(cj.value("discordShowChar", true));
                        std::string aid = cj.value("discordAppId", "");
                        if (!aid.empty()) discord_.SetAppId(aid);
                    }
                }
            }
            const bool inVeh = (lastSentPlayerSnap_.vehicleId != INVALID_ENTITY_ID && lastSentPlayerSnap_.vehicleId != 0);
            const char* activity = !connected_.load() ? "In Menu"
                                 : (inVeh ? (lastSentPlayerSnap_.seatIndex == 0 ? "Driving in Liberty City" : "In a vehicle")
                                          : "Walking in Liberty City");
            discord_.UpdatePresence("FourM Multiplayer",
                                    connected_.load() ? serverEp_.ToString() : "",
                                    connected_.load() ? static_cast<int>(remotePlayers_.size() + 1) : 0,
                                    32,
                                    lua_.LocalPlayerName(),
                                    activity);
        }
        s_prevTelemetryMs = nowMs;
        s_prevBytesIn = bytesIn_;
        s_prevBytesOut = bytesOut_;
    }
    if (nowMs >= lastStatsMs_ + 5000) {
        float window = lastStatsMs_ ? (nowMs - lastStatsMs_)*.001f : 5.f;
        lastStatsMs_ = nowMs;
        GTAIVAdapter::Log("[Sync] rttMs=" + std::to_string(peer_.GetRttMs()) +
            " retries=" + std::to_string(peer_.Retries()) + " snapshotGaps=" + std::to_string(peer_.SequenceGaps()) +
            " rxBytesPerSec=" + std::to_string(uint64_t(bytesIn_/window)) +
            " txBytesPerSec=" + std::to_string(uint64_t(bytesOut_/window)));
        bytesIn_ = bytesOut_ = 0;
        auto report = [](const char* category, uint32_t id, const MotionStats& s) {
            char buf[256];
            std::snprintf(buf,sizeof(buf),
                "[Motion] %s=%u jitterMs=%.1f delayMs=%.1f ageMs=%.1f predictionError=%.3f samples=%u repeated=%u old=%u predictedFrames=%u resets=%u",
                category,id,s.jitterMs,s.delayMs,s.ageMs,s.error,s.samples,s.repeats,s.reordered,s.predictions,s.resets);
            GTAIVAdapter::Log(buf);
        };
        for (const auto& [id, p] : remotePlayers_) report("player",id,p.interp.Stats());
        for (const auto& [id, v] : remoteVehicles_) report("vehicle",id,v.interp.Stats());
    }
}

void ClientNetwork::ProcessIncoming(uint64_t nowMs) {
    uint8_t buf[MAX_PACKET_SIZE];
    Endpoint src{};
    for (int i = 0; i < 64; ++i) {
        int n = socket_.RecvFrom(src, buf, sizeof(buf));
        if (n <= 0) break;
        if (static_cast<size_t>(n) < sizeof(PacketHeader)) continue;
        PacketHeader hdr{};
        std::memcpy(&hdr, buf, sizeof(hdr));
        if (!(src == serverEp_) || !ValidateHeader(hdr, static_cast<size_t>(n))) continue;

        bytesIn_ += n;
        lastRecvMs_ = nowMs;
        if (!connected_.load() && (hdr.flags & PF_ORDERED)) peer_.UseOrdered();
        peer_.ProcessIncomingAck(hdr.ack, nowMs);

        if (hdr.flags & PF_RELIABLE) {
            bool isNew = peer_.AcceptIncomingReliable(hdr.seq);
            auto ack = BuildPacket(PacketType::Ack, PF_NONE, 0, peer_.LastRemoteSeq(), {});
            if (socket_.SendTo(serverEp_, ack.data(), ack.size())) bytesOut_ += ack.size();
            if (!isNew) continue;
        } else if (hdr.flags & PF_SEQUENCED) {
            bool fresh = peer_.AcceptIncomingUnreliable(hdr.seq);
            // Different entities share the datagram counter. Their source
            // timestamps decide freshness, so a late car cannot drop a ped.
            if (!fresh && (!peer_.Ordered() || (hdr.type != uint8_t(PacketType::PlayerState) &&
                hdr.type != uint8_t(PacketType::VehicleState) && hdr.type != uint8_t(PacketType::StateBatch) &&
                hdr.type != uint8_t(PacketType::CloneSync) && hdr.type != uint8_t(PacketType::CloneBatch)))) continue;
        }

        ByteReader r(buf + sizeof(hdr), hdr.payloadSize);
        auto type = static_cast<PacketType>(hdr.type);
        if (type == PacketType::CloneBatch && peer_.Ordered() && hdr.flags == PF_SEQUENCED) {
            const uint8_t* ptr = buf + sizeof(hdr);
            size_t rem = hdr.payloadSize;
            while (rem >= 2) {
                uint16_t recLen = static_cast<uint16_t>(ptr[0]) | (static_cast<uint16_t>(ptr[1]) << 8);
                ptr += 2;
                rem -= 2;
                if (recLen == 0 || recLen > rem) break;
                ApplyCloneDeltaRecord(ptr, recLen, nowMs, false);
                ptr += recLen;
                rem -= recLen;
            }
        } else if (type == PacketType::CloneCreate || type == PacketType::CloneSync) {
            ApplyCloneDeltaRecord(buf + sizeof(hdr), hdr.payloadSize, nowMs, type == PacketType::CloneCreate);
        } else if (type == PacketType::CloneRemove) {
            uint32_t netId = r.ReadU32();
            if (r.Ok()) {
                uint16_t remPid = INVALID_PLAYER_ID;
                uint32_t remVid = INVALID_ENTITY_ID;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    auto cit = cloneStates_.find(netId);
                    if (cit != cloneStates_.end()) {
                        if (cit->second.type == NetEntityType::Player) {
                            remPid = cit->second.player.playerId;
                            remotePlayers_.erase(remPid);
                        } else if (cit->second.type == NetEntityType::Vehicle) {
                            remVid = cit->second.vehicle.entityId;
                            remoteVehicles_.erase(remVid);
                        }
                        cloneStates_.erase(cit);
                    }
                    pendingBaselineAcks_.erase(netId);
                }
                if (remPid != INVALID_PLAYER_ID) adapter_.RemoveRemotePlayer(remPid);
                if (remVid != INVALID_ENTITY_ID) adapter_.RemoveNetworkVehicle(remVid);
            }
        } else if (type == PacketType::GameEvent) {
            GameEventMessage ev{};
            if (ReadGameEvent(r, ev)) {
                if (ev.eventType == GameEventType::AuthorityChange) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    auto cit = cloneStates_.find(ev.netId);
                    if (cit != cloneStates_.end()) {
                        cit->second.authorityEpoch = ev.authorityEpoch;
                        if (cit->second.type == NetEntityType::Vehicle) {
                            uint32_t vid = cit->second.vehicle.entityId;
                            cit->second.vehicle.ownerPlayerId = ev.sourcePlayerId;
                            auto vit = remoteVehicles_.find(vid);
                            if (vit != remoteVehicles_.end()) {
                                vit->second.interp.Clear();
                                vit->second.ownerPlayerId = ev.sourcePlayerId;
                            }
                            adapter_.SetLocalAuthority(vid, ev.sourcePlayerId == localPlayerId_);
                        }
                    }
                } else if (ev.eventType == GameEventType::Explosion && ev.sourcePlayerId != localPlayerId_) {
                    adapter_.TriggerRemoteExplosion(ev.vecA, ev.paramA, ev.valueA > 0.1f ? ev.valueA : 1.0f);
                } else if (ev.eventType == GameEventType::VehicleDamage && ev.sourcePlayerId != localPlayerId_) {
                    uint32_t vid = (ev.netId >= 0x20000000u && ev.netId < 0x30000000u) ? (ev.netId - 0x20000000u) : ev.netId;
                    adapter_.ApplyRemoteVehDamage(vid, ev.vecA, ev.valueA);
                }
            }
        } else if (type == PacketType::StateBatch && peer_.Ordered() && hdr.flags == PF_SEQUENCED) {
            std::lock_guard lock(mutex_);
            DecodeBatch(buf+sizeof(hdr),hdr.payloadSize,[&](const PlayerStateSnapshot& s) {
                auto it=remotePlayers_.find(s.playerId);
                if (it!=remotePlayers_.end()) it->second.interp.Push(nowMs,s);
            },[&](const VehicleStateSnapshot& s) {
                auto it=remoteVehicles_.find(s.entityId);
                if (it!=remoteVehicles_.end() && it->second.ownerPlayerId==s.ownerPlayerId &&
                    s.ownerPlayerId!=localPlayerId_) it->second.interp.Push(nowMs,s);
            });
        } else if (type == PacketType::HandshakeAck) {
            uint8_t ok = r.ReadU8();
            uint16_t pid = r.ReadU16();
            std::string info = r.ReadString(128);
            if (!r.Ok()) { GTAIVAdapter::Log("[Net] Malformed handshake response"); continue; }
            if (ok == 1) {
                localPlayerId_ = pid;
                connected_.store(true);
                GTAIVAdapter::Log("[Net] HandshakeAck OK: localPlayerId=" + std::to_string(pid) + " server='" + info + "'");
                adapter_.PushNotification("Connected to " + info);
                UpdateOverlayPlayerList();
            } else {
                GTAIVAdapter::Log("[Net] HandshakeAck REJECTED: " + info);
                adapter_.PushNotification("Connection rejected: " + info);
                Disconnect();
                return;
            }
        } else if (type == PacketType::PlayerJoin) {
            uint16_t pid = r.ReadU16();
            std::string name = r.ReadString(64);
            auto st = r.ReadPlayerState();
            GTAIVAdapter::Log("[Net] Recv PlayerJoin pid=" + std::to_string(pid) + " name='" + name +
                              "' pos=(" + std::to_string(st.position.x) + "," +
                              std::to_string(st.position.y) + "," + std::to_string(st.position.z) + ")");
            if (r.Ok() && pid != localPlayerId_) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    remotePlayers_[pid].name = name;
                    remotePlayers_[pid].interp.Push(nowMs, st);
                }
                adapter_.SpawnRemotePlayer(pid, name, st);
                UpdateOverlayPlayerList();
            }
        } else if (type == PacketType::PlayerLeave) {
            uint16_t pid = r.ReadU16();
            GTAIVAdapter::Log("[Net] Recv PlayerLeave pid=" + std::to_string(pid));
            if (r.Ok()) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    remotePlayers_.erase(pid);
                }
                adapter_.RemoveRemotePlayer(pid);
                UpdateOverlayPlayerList();
            }
        } else if (type == PacketType::PlayerSpawn) {
            auto st = r.ReadPlayerState();
            GTAIVAdapter::Log("[Net] Recv PlayerSpawn pid=" + std::to_string(st.playerId) +
                              " pos=(" + std::to_string(st.position.x) + "," +
                              std::to_string(st.position.y) + "," + std::to_string(st.position.z) + ")");
            if (r.Ok()) {
                if (st.playerId == localPlayerId_) {
                    adapter_.ApplyLocalSpawn(st.position, st.health);
                } else {
                    std::string rName = "Player#" + std::to_string(st.playerId);
                    bool needSpawn = false;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        auto it = remotePlayers_.find(st.playerId);
                        if (it != remotePlayers_.end()) {
                            rName = it->second.name;
                            it->second.interp.Push(nowMs, st);
                        } else {
                            remotePlayers_[st.playerId].name = rName;
                            remotePlayers_[st.playerId].interp.Push(nowMs, st);
                            needSpawn = true;
                        }
                    }
                    if (needSpawn) {
                        adapter_.SpawnRemotePlayer(st.playerId, rName, st);
                        UpdateOverlayPlayerList();
                    } else {
                        // Reset interpolation buffer on authoritative spawn/teleport
                        std::lock_guard<std::mutex> lock(mutex_);
                        remotePlayers_[st.playerId].interp.Clear();
                        remotePlayers_[st.playerId].interp.Push(nowMs, st);
                        adapter_.UpdateRemotePlayer(st.playerId, st);
                    }
                }
            }
        } else if (type == PacketType::PlayerState) {
            auto st = r.ReadPlayerState();
            if (peer_.Ordered() && !remotePlayers_.count(st.playerId)) continue;
            if (r.Ok() && st.playerId != localPlayerId_) {
                bool needSpawn = false;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    auto it = remotePlayers_.find(st.playerId);
                    if (it == remotePlayers_.end()) {
                        remotePlayers_[st.playerId].name = "Player#" + std::to_string(st.playerId);
                        remotePlayers_[st.playerId].interp.Push(nowMs, st);
                        needSpawn = true;
                    } else {
                        // Push ONLY into interpolation buffer; Tick() applies smoothly (eliminates raw snap-back jitter)
                        it->second.interp.Push(nowMs, st);
                    }
                }
                if (needSpawn) {
                    GTAIVAdapter::Log("[Net] Recv first PlayerState (late-join spawn) pid=" + std::to_string(st.playerId) +
                                      " pos=(" + std::to_string(st.position.x) + "," +
                                      std::to_string(st.position.y) + "," + std::to_string(st.position.z) + ")");
                    adapter_.SpawnRemotePlayer(st.playerId, "Player#" + std::to_string(st.playerId), st);
                    UpdateOverlayPlayerList();
                }
            }
        } else if (type == PacketType::VehicleCreate) {
            auto vs = r.ReadVehicleState();
            if (r.Ok()) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    auto& rvi = remoteVehicles_[vs.entityId];
                    rvi.ownerPlayerId = vs.ownerPlayerId;
                    rvi.interp.Clear();
                    rvi.interp.Push(nowMs, vs);
                }
                if (vs.ownerPlayerId == localPlayerId_ && pendingBindCarHandle_ != 0) {
                    adapter_.BindCreatedVehicle(pendingBindCarHandle_, vs);
                    pendingBindCarHandle_ = 0;
                } else {
                    adapter_.CreateNetworkVehicle(vs);
                }
            }
        } else if (type == PacketType::VehicleDestroy) {
            uint32_t vehId = r.ReadU32();
            if (r.Ok()) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    remoteVehicles_.erase(vehId);
                }
                adapter_.RemoveNetworkVehicle(vehId);
            }
        } else if (type == PacketType::VehicleState) {
            auto vs = r.ReadVehicleState();
            if (peer_.Ordered() && !remoteVehicles_.count(vs.entityId)) continue;
            if (r.Ok()) {
                std::lock_guard<std::mutex> lock(mutex_);
                auto& rvi = remoteVehicles_[vs.entityId];
                if (peer_.Ordered()) {
                    if (hdr.flags & PF_RELIABLE) {
                        // Handoff carries the previous simulator's timestamp.
                        // Await a fresh sample before starting the new clock.
                        rvi.interp.Clear();
                        rvi.ownerPlayerId = vs.ownerPlayerId;
                        adapter_.SetLocalAuthority(vs.entityId, vs.ownerPlayerId == localPlayerId_);
                        adapter_.UpdateNetworkVehicle(vs);
                        continue;
                    }
                    if (rvi.ownerPlayerId != vs.ownerPlayerId) continue;
                }
                rvi.ownerPlayerId = vs.ownerPlayerId;
                if (vs.ownerPlayerId != localPlayerId_) {
                    rvi.interp.Push(nowMs, vs);
                }
            }
        } else if (type == PacketType::PlayerEnterVeh) {
            uint16_t pid = r.ReadU16();
            uint32_t vehId = r.ReadU32();
            int8_t seat = r.ReadI8();
            if (r.Ok() && pid != localPlayerId_) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (!peer_.Ordered() && seat == 0) {
                        auto vit = remoteVehicles_.find(vehId);
                        if (vit != remoteVehicles_.end()) vit->second.ownerPlayerId = pid;
                    }
                }
                adapter_.PutPlayerInVehicle(pid, vehId, seat);
            }
        } else if (type == PacketType::PlayerExitVeh) {
            uint16_t pid = r.ReadU16();
            uint32_t vehId = (r.Remaining() >= 4) ? r.ReadU32() : INVALID_ENTITY_ID;
            if (r.Ok() && pid != localPlayerId_) {
                if (!peer_.Ordered() && vehId != INVALID_ENTITY_ID) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    auto vit = remoteVehicles_.find(vehId);
                    if (vit != remoteVehicles_.end() && vit->second.ownerPlayerId == pid) {
                        vit->second.ownerPlayerId = INVALID_PLAYER_ID;
                    }
                }
                adapter_.PutPlayerInVehicle(pid, INVALID_ENTITY_ID, -1);
            }
        } else if (type == PacketType::ChatMessage) {
            std::string sender = r.ReadString(64);
            std::string msg = r.ReadString(256);
            if (r.Ok()) {
                std::lock_guard<std::mutex> qlk(luaQueueMutex_);
                if (!adapter_.hasHtmlChat) adapter_.PushChatMessage(sender,msg);
                nlohmann::json evArgs = nlohmann::json::array({sender, nlohmann::json::array({245, 166, 35}), msg});
                pendingNetEvents_.push_back({"chatMessage", evArgs.dump()});
            }
        } else if (type == PacketType::WorldSync) {
            int h = r.ReadI32();
            int m = r.ReadI32();
            int w = r.ReadI32();
            if (r.Ok()) {
                if (h >= 0 && h < 24 && m >= 0 && m < 60) {
                    adapter_.SetTime(h, m);
                }
                if (w >= 0 && w <= 9) {
                    adapter_.SetWeather(w);
                }
            }
        } else if (type == PacketType::NetEvent) {
            std::string evName = r.ReadString(128);
            std::string jsonArgs = r.ReadString(1300);
            if (r.Ok()) {
                std::lock_guard<std::mutex> qlk(luaQueueMutex_);
                if (evName == "ft_login:result" && (jsonArgs == "[1]" || jsonArgs == "[2]")) {
                    sentInitialSpawn_ = false;
                    lastSentVehicleId_ = INVALID_ENTITY_ID;
                }
                pendingNetEvents_.push_back({std::move(evName), std::move(jsonArgs)});
            }
        } else if (type == PacketType::NetEventChunk) {
            uint32_t msgId = r.ReadU32();
            uint16_t chunkIdx = r.ReadU16();
            uint16_t totalChunks = r.ReadU16();
            std::string evName = r.ReadString(128);
            std::string chunkData = r.ReadString(1100);
            if (r.Ok() && totalChunks > 0 && totalChunks <= 64 && chunkIdx < totalChunks) {
                struct ChunkAsm {
                    std::string evName;
                    uint16_t total = 0;
                    uint16_t received = 0;
                    std::vector<std::string> parts;
                    std::vector<uint8_t> got;
                };
                static std::mutex s_chunkMutex;
                static std::unordered_map<uint32_t, ChunkAsm> s_chunks;
                std::lock_guard<std::mutex> clk(s_chunkMutex);
                if (s_chunks.size() > 64) s_chunks.clear();
                auto& asmBuf = s_chunks[msgId];
                if (asmBuf.total != totalChunks) {
                    asmBuf.evName = evName;
                    asmBuf.total = totalChunks;
                    asmBuf.received = 0;
                    asmBuf.parts.assign(totalChunks, {});
                    asmBuf.got.assign(totalChunks, 0);
                }
                if (!asmBuf.got[chunkIdx]) {
                    asmBuf.got[chunkIdx] = 1;
                    asmBuf.parts[chunkIdx] = std::move(chunkData);
                    ++asmBuf.received;
                }
                if (asmBuf.received == asmBuf.total) {
                    std::string fullArgs;
                    for (const auto& part : asmBuf.parts) fullArgs += part;
                    std::string doneName = std::move(asmBuf.evName);
                    s_chunks.erase(msgId);
                    std::lock_guard<std::mutex> qlk(luaQueueMutex_);
                    if (doneName == "ft_login:result" && (fullArgs == "[1]" || fullArgs == "[2]")) {
                        sentInitialSpawn_ = false;
                        lastSentVehicleId_ = INVALID_ENTITY_ID;
                    }
                    pendingNetEvents_.push_back({std::move(doneName), std::move(fullArgs)});
                }
            }
        } else if (type == PacketType::WeaponFire) {
            uint16_t shooterId = r.ReadU16();
            Vec3 muzzle = r.ReadVec3();
            Vec3 target = r.ReadVec3();
            uint32_t weapon = r.ReadU32();
            if (r.Ok() && shooterId != localPlayerId_) {
                adapter_.FireRemoteWeaponShot(shooterId, muzzle, target, weapon);
            }
        } else if (type == PacketType::PlayerDamage) {
            uint16_t attackerId = r.ReadU16();
            float damage = r.ReadF32();
            uint32_t weapon = r.ReadU32();
            uint8_t hitKind = 0;
            Vec3 impulse{};
            if (r.Remaining() >= 13) {
                hitKind = r.ReadU8();
                impulse = r.ReadVec3();
            }
            if (r.Ok() && attackerId != localPlayerId_ && hitKind >= 1 && hitKind <= 3 &&
                std::isfinite(damage) && damage > 0.0f &&
                std::isfinite(impulse.x) && std::isfinite(impulse.y) && std::isfinite(impulse.z)) {
                adapter_.PushIncomingImpact(attackerId, damage, weapon, hitKind, impulse);
            }
        } else if (type == PacketType::StateBagUpdate) {
            std::string bagName = r.ReadString(64);
            std::string key = r.ReadString(64);
            std::string valJson = r.ReadString(2048);
            bool replicated = (r.ReadU8() != 0);
            if (r.Ok() && !bagName.empty() && !key.empty()) {
                std::lock_guard<std::mutex> qlk(luaQueueMutex_);
                pendingStateBags_.push_back({std::move(bagName), std::move(key), std::move(valJson), replicated});
            }
        } else if (type == PacketType::RoutingBucket) {
            uint32_t bucket = r.ReadU32();
            if (r.Ok()) {
                localRoutingBucket_.store(bucket);
            }
        } else if (type == PacketType::ResourceCtrl) {
            uint8_t op = r.ReadU8();
            std::string resName = r.ReadString(64);
            uint16_t httpPort = r.ReadU16();
            std::string manifestJson = r.ReadString(1100);
            if (r.Ok() && !resName.empty()) {
                if (op == 1 && !cacheDir_.empty() && httpPort > 0 && !manifestJson.empty()) {
                    std::string epHost = serverEp_.ToString();
                    size_t colon = epHost.find(':');
                    if (colon != std::string::npos) epHost.resize(colon);
                    SyncHotReloadFiles(epHost, httpPort, cacheDir_, resName, manifestJson);
                }
                std::lock_guard<std::mutex> qlk(luaQueueMutex_);
                pendingResourceCtrls_.push_back({op, std::move(resName), std::move(manifestJson)});
            }
        } else if (type == PacketType::Disconnect) {
            std::string reason = r.ReadString(128);
            connected_.store(false);
    discord_.Close();
            Disconnect();
            adapter_.PushNotification("Disconnected: " + reason);
            return;
        }
    }
}

void ClientNetwork::SyncOverlayBounds() {
    lua_.SyncNuiBounds();
}

bool ClientNetwork::EnsureLauncherUi(const std::string& launcherUrl) {
    if (launcherUrl.empty()) return false;
    if (!lua_.EnsureNuiInitialized()) return false;
    lua_.ShowLauncherUi(launcherUrl);
    return true;
}

void ClientNetwork::HideLauncherUi() {
    lua_.HideLauncherUi();
}

void ClientNetwork::ApplyCloneDeltaRecord(const uint8_t* data, size_t len, uint64_t nowMs, bool isCreate) {
    if (!data || len < 1) return;
    ByteReader r(data, len);
    auto et = static_cast<NetEntityType>(data[0]);
    uint32_t netId = INVALID_ENTITY_ID;
    uint32_t stateVer = 0;
    uint32_t epoch = 0;
    uint16_t dirtyMask = 0;

    bool spawnPlayer = false;
    bool createVeh = false;
    PlayerStateSnapshot playerSnap{};
    VehicleStateSnapshot vehSnap{};

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (et == NetEntityType::Player) {
            if (len < 19) return;
            uint32_t peekNid = 0;
            std::memcpy(&peekNid, data + 1, 4);
            auto cit = cloneStates_.find(peekNid);
            if (!isCreate && cit == cloneStates_.end()) {
                ByteWriter rq;
                rq.WriteU32(peekNid);
                QueueReliable(PacketType::BaselineReq, rq.Data());
                return;
            }
            auto& cs = cloneStates_[peekNid];
            cs.type = NetEntityType::Player;
            PlayerStateSnapshot tmp = cs.player;
            if (!ReadPlayerDelta(r, netId, stateVer, epoch, dirtyMask, tmp) || r.Remaining() != 0) return;
            if (!isCreate && (epoch < cs.authorityEpoch || stateVer <= cs.lastAppliedVersion)) return;
            cs.player = tmp;
            cs.lastAppliedVersion = stateVer;
            cs.authorityEpoch = epoch;
            pendingBaselineAcks_[netId] = stateVer;
            if (tmp.playerId != localPlayerId_) {
                auto rit = remotePlayers_.find(tmp.playerId);
                if (rit == remotePlayers_.end()) {
                    remotePlayers_[tmp.playerId].name = "Player#" + std::to_string(tmp.playerId);
                    remotePlayers_[tmp.playerId].interp.Push(nowMs, tmp);
                    spawnPlayer = true;
                    playerSnap = tmp;
                } else {
                    rit->second.interp.Push(nowMs, tmp);
                }
            }
        } else if (et == NetEntityType::Vehicle) {
            if (len < 21) return;
            uint32_t peekNid = 0;
            std::memcpy(&peekNid, data + 1, 4);
            auto cit = cloneStates_.find(peekNid);
            if (!isCreate && cit == cloneStates_.end()) {
                ByteWriter rq;
                rq.WriteU32(peekNid);
                QueueReliable(PacketType::BaselineReq, rq.Data());
                return;
            }
            auto& cs = cloneStates_[peekNid];
            cs.type = NetEntityType::Vehicle;
            VehicleStateSnapshot tmp = cs.vehicle;
            if (!ReadVehicleDelta(r, netId, stateVer, epoch, dirtyMask, tmp) || r.Remaining() != 0) return;
            if (!isCreate && (epoch < cs.authorityEpoch || stateVer <= cs.lastAppliedVersion)) return;
            bool ownerChanged = (epoch != cs.authorityEpoch) || (tmp.ownerPlayerId != cs.vehicle.ownerPlayerId);
            cs.vehicle = tmp;
            cs.lastAppliedVersion = stateVer;
            cs.authorityEpoch = epoch;
            pendingBaselineAcks_[netId] = stateVer;

            if ((tmp.entityId & 0x08000000u) != 0) {
                if (tmp.ownerPlayerId != localPlayerId_) {
                    std::lock_guard<std::mutex> qlk(luaQueueMutex_);
                    pendingWorldMotions_.push_back({
                        tmp.entityId & 0x07FFFFFFu,
                        tmp.extrasMask,
                        tmp.position,
                        tmp.rotation.z,
                        tmp.velocity.Length(),
                        false,
                        tmp.velocity,
                        tmp.rotation.x,
                        tmp.rotation.y,
                        tmp.health,
                        tmp.flags
                    });
                }
            } else {
                auto vit = remoteVehicles_.find(tmp.entityId);
                if (vit == remoteVehicles_.end()) {
                    auto& rvi = remoteVehicles_[tmp.entityId];
                    rvi.ownerPlayerId = tmp.ownerPlayerId;
                    rvi.interp.Clear();
                    rvi.interp.Push(nowMs, tmp);
                    createVeh = true;
                    vehSnap = tmp;
                } else {
                    if (ownerChanged) {
                        vit->second.interp.Clear();
                        vit->second.ownerPlayerId = tmp.ownerPlayerId;
                        adapter_.SetLocalAuthority(tmp.entityId, tmp.ownerPlayerId == localPlayerId_);
                    }
                    if (tmp.ownerPlayerId != localPlayerId_) {
                        vit->second.interp.Push(nowMs, tmp);
                    }
                }
            }
        } else if (et == NetEntityType::Ped) {
            if (len < 21) return;
            uint32_t peekNid = 0;
            std::memcpy(&peekNid, data + 1, 4);
            auto& cs = cloneStates_[peekNid];
            cs.type = NetEntityType::Ped;
            if (ReadPedDelta(r, netId, stateVer, epoch, dirtyMask, cs.ped)) {
                cs.lastAppliedVersion = stateVer;
                cs.authorityEpoch = epoch;
                pendingBaselineAcks_[netId] = stateVer;
                if (cs.ped.ownerPlayerId != localPlayerId_) {
                    std::lock_guard<std::mutex> qlk(luaQueueMutex_);
                    pendingWorldMotions_.push_back({
                        cs.ped.entityId,
                        cs.ped.aiTaskId,
                        cs.ped.position,
                        cs.ped.heading,
                        cs.ped.speed,
                        cs.ped.ragdoll,
                        cs.ped.velocity,
                        0.0f,
                        0.0f,
                        cs.ped.health,
                        cs.ped.moveFlags
                    });
                }
            }
        } else if (et == NetEntityType::Object) {
            if (len < 21) return;
            uint32_t peekNid = 0;
            std::memcpy(&peekNid, data + 1, 4);
            auto& cs = cloneStates_[peekNid];
            cs.type = NetEntityType::Object;
            if (ReadObjectDelta(r, netId, stateVer, epoch, dirtyMask, cs.object)) {
                cs.lastAppliedVersion = stateVer;
                cs.authorityEpoch = epoch;
                pendingBaselineAcks_[netId] = stateVer;
            }
        }
    }

    if (spawnPlayer) {
        adapter_.SpawnRemotePlayer(playerSnap.playerId, "Player#" + std::to_string(playerSnap.playerId), playerSnap);
        UpdateOverlayPlayerList();
    }
    if (createVeh) {
        if (vehSnap.ownerPlayerId == localPlayerId_ && pendingBindCarHandle_ != 0) {
            adapter_.BindCreatedVehicle(pendingBindCarHandle_, vehSnap);
            pendingBindCarHandle_ = 0;
        } else {
            adapter_.CreateNetworkVehicle(vehSnap);
        }
    }
}

void ClientNetwork::EmitLocalGameplayEvents(const PlayerStateSnapshot& st) {
    if (!connected_.load() || localPlayerId_ == INVALID_PLAYER_ID) return;
    auto sendEv = [&](GameEventType t, uint32_t pA = 0, uint32_t pB = 0) {
        GameEventMessage ev{};
        ev.eventType = t;
        ev.netId = ReplicationWorld::PlayerNetId(localPlayerId_);
        ev.sourcePlayerId = localPlayerId_;
        ev.paramA = pA;
        ev.paramB = pB;
        ev.vecA = st.position;
        ByteWriter w;
        WriteGameEvent(w, ev);
        QueueReliable(PacketType::GameEvent, w.Data());
    };
    if (st.weaponHash != prevLocalWeapon_) {
        sendEv(GameEventType::WeaponSwitch, st.weaponHash, prevLocalWeapon_);
        prevLocalWeapon_ = st.weaponHash;
    }
    if ((st.moveFlags & PMF_RELOADING) && !(prevLocalMoveFlags_ & PMF_RELOADING)) {
        sendEv(GameEventType::WeaponReload, st.weaponHash);
    }
    if ((st.moveFlags & PMF_JUMPING) && !(prevLocalMoveFlags_ & PMF_JUMPING)) {
        sendEv(GameEventType::PlayerJump);
    }
    if ((st.moveFlags & PMF_RAGDOLL) != (prevLocalMoveFlags_ & PMF_RAGDOLL)) {
        sendEv((st.moveFlags & PMF_RAGDOLL) ? GameEventType::RagdollStart : GameEventType::RagdollStop);
    }
    if ((st.moveFlags & PMF_DEAD) && !(prevLocalMoveFlags_ & PMF_DEAD)) {
        sendEv(GameEventType::PlayerDeath);
    }
    prevLocalMoveFlags_ = st.moveFlags;
}

void ClientNetwork::UpdateOverlayPlayerList() {
    std::vector<OverlayPlayerEntry> list;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (localPlayerId_ != INVALID_PLAYER_ID) {
            list.push_back({localPlayerId_, playerName_.empty() ? "You" : playerName_, 0});
        }
        for (const auto& [pid, ri] : remotePlayers_) {
            list.push_back({pid, ri.name, 0});
        }
    }
    adapter_.SetPlayerList(list);
}

void ClientNetwork::TickLuaOnGameThread() {
    bool doLoad = false, reset = false;
    uint16_t pid = 0;
    std::string pname;
    std::vector<PendingNetEvent> events;
    std::vector<PendingStateBag> bagUpdates;
    std::vector<PendingWorldMotion> worldMotions;
    std::vector<PendingResourceCtrl> resCtrls;
    std::vector<std::string> cmds;
    {
        std::lock_guard<std::mutex> qlk(luaQueueMutex_);
        reset = resetLua_;
        resetLua_ = false;
        if (pendingLoadResources_) {
            doLoad = true;
            pendingLoadResources_ = false;
            pid = pendingLocalIdForLua_;
            pname = pendingLocalNameForLua_;
        }
        events.swap(pendingNetEvents_);
        bagUpdates.swap(pendingStateBags_);
        worldMotions.swap(pendingWorldMotions_);
        resCtrls.swap(pendingResourceCtrls_);
        cmds.swap(pendingClientCommands_);
    }

    if (reset) {
        adapter_.CloseScriptMenu();
        lua_.DispatchNetEvent("fourm:sessionEnding","[]");
        lua_.Init("natives_iv.lua");
    }
    if (doLoad) {
        lua_.SetLocalPlayerInfo(pid, pname);
        lua_.LoadDownloadedResources(cacheDir_);
    }
    for (const auto& rc : resCtrls) {
        if (rc.op == 0) {
            lua_.StopClientResource(rc.resName);
        } else if (rc.op == 1) {
            lua_.ReloadClientResource(cacheDir_, rc.resName, rc.manifestJson);
        }
    }
    for (const auto& sb : bagUpdates) {
        lua_.DispatchStateBagChange(sb.bagName, sb.key, sb.valJson, sb.replicated);
    }
    for (const auto& wm : worldMotions) {
        nlohmann::json args = nlohmann::json::array({
            wm.worldId, wm.epoch, wm.pos.x, wm.pos.y, wm.pos.z, wm.heading, wm.speed, wm.ragdoll,
            wm.vel.x, wm.vel.y, wm.vel.z, wm.pitch, wm.roll, wm.health, wm.flags
        });
        lua_.DispatchNetEvent("world:motion", args.dump(), "shared-world");
    }
    for (const auto& cmdLine : cmds) {
        lua_.ExecuteClientCommand(cmdLine);
    }
    for (const auto& ev : events) {
        lua_.DispatchNetEvent(ev.name, ev.jsonArgs);
    }
    auto now = UdpSocket::NowMs();
    static uint64_t lastSync = 0;
    if (now - lastSync >= 250) { lua_.SyncNuiBounds(); lastSync = now; }
    lua_.Tick(now);
}

} // namespace fourm::client
