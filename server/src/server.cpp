#include "fourm_server/server.hpp"
#include "fourm_server/logger.hpp"
#include "fourm/serializer.hpp"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fourm::server {

int CheckAccount(const std::string&, const std::string&);

void Server::Activate(uint16_t id, const std::string& name) {
    {
        std::lock_guard lock(mutex_);
        auto it = players_.find(id);
        if (it == players_.end()) return;
        ByteWriter join;
        join.WriteU16(id);
        join.WriteString(name);
        join.WritePlayerState(it->second.state);
        for (auto& [otherId, other] : players_) {
            if (otherId != id) SendReliableTo(other, PacketType::PlayerJoin, join.Data());
        }
    }
    resources_.DispatchServerEvent("playerJoining", id, nlohmann::json::array({name}).dump());
    ConnectedPlayer p;
    if (GetPlayerSnapshot(id, p)) resources_.DispatchServerEvent("playerActivated", id, "[]");
}

namespace {
bool ValidUtf8(const std::string& value) {
    try { (void)nlohmann::json(value).dump(); return true; }
    catch (const nlohmann::json::exception&) { return false; }
}

bool IsFiniteVec3(const Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) &&
           std::abs(v.x) < 20000.0f && std::abs(v.y) < 20000.0f && std::abs(v.z) < 10000.0f;
}

bool IsFiniteQuat(const Quat& q) {
    if (!q.IsFinite()) return false;
    float ns = q.NormSq();
    return ns > 0.01f && ns < 100.0f;
}

bool ValidPlayerState(const PlayerStateSnapshot& s) {
    return IsFiniteVec3(s.position) && IsFiniteVec3(s.velocity) && IsFiniteVec3(s.aimTarget)
        && std::isfinite(s.heading) && std::isfinite(s.health) && std::isfinite(s.armor);
}

bool ValidVehicleState(const VehicleStateSnapshot& s) {
    return IsFiniteVec3(s.position) && IsFiniteVec3(s.velocity) && IsFiniteVec3(s.rotation)
        && IsFiniteVec3(s.angularVelocity) && std::isfinite(s.health) && std::isfinite(s.engineHealth)
        && std::isfinite(s.steeringAngle) && std::isfinite(s.throttle) && std::isfinite(s.brake);
}

std::string HexU32(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof(b), "%08X", v);
    return std::string(b);
}
} // namespace

Server::Server(ServerConfig cfg) : cfg_(std::move(cfg)), resources_(*this) {}

Server::~Server() {
    Stop();
}

void Server::LoadBans() {
    std::ifstream f(cfg_.bansFile);
    if (!f.is_open()) return;
    try {
        nlohmann::json j = nlohmann::json::parse(f);
        if (j.is_array()) {
            for (const auto& item : j) {
                if (item.is_string()) bannedIps_.insert(item.get<std::string>());
            }
        }
    } catch (...) {}
}

void Server::SaveBans() {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(cfg_.bansFile).parent_path(), ec);
    std::ofstream f(cfg_.bansFile);
    if (!f.is_open()) return;
    nlohmann::json j = nlohmann::json::array();
    for (const auto& ip : bannedIps_) j.push_back(ip);
    f << j.dump(2);
}

bool Server::Start() {
    if (!UdpSocket::InitPlatform()) {
        Logger::Log(LogLevel::Error, "Net", "WSAStartup failed");
        return false;
    }

    LoadBans();

    if (!socket_.Open(cfg_.port, true, cfg_.bindIp)) {
        UdpSocket::ShutdownPlatform();
        Logger::Log(LogLevel::Error, "Net", "Failed to bind UDP port " + std::to_string(cfg_.port));
        return false;
    }

    if (!http_.Start(
            cfg_.port,
            [this]() { return BuildInfoJson(); },
            [this]() { return BuildPlayersJson(); },
            [this]() { return resources_.BuildResourcesJson(); },
            [this](const std::string& res, const std::string& rel, std::string& outBytes) {
                return resources_.ReadStreamedFile(res, rel, outBytes);
            }, cfg_.bindIp)) {
        Logger::Log(LogLevel::Warn, "HTTP", "HTTP discovery port bind failed (UDP still active)");
    }

    if (!resources_.Init()) {
        http_.Stop();
        socket_.Close();
        UdpSocket::ShutdownPlatform();
        Logger::Log(LogLevel::Error, "Resource", "Failed to initialize Lua 5.4 runtime");
        return false;
    }

    for (const auto& res : cfg_.ensureResources) {
        bool loaded = resources_.EnsureResource(cfg_.resourcesDir, res);
        if (res == "login" && (!loaded || !loginRequired_)) {
            Logger::Log(LogLevel::Error, "Auth", "Login resource failed to start");
            resources_.Shutdown();
            http_.Stop();
            socket_.Close();
            UdpSocket::ShutdownPlatform();
            return false;
        }
    }

    startTimeMs_ = UdpSocket::NowMs();
    worldClockMs_ = startTimeMs_;
    resources_.SetRuntimeHotReloadEnabled(true);
    running_.store(true);
    Logger::Log(LogLevel::Info, "Server", "FourMServer '" + cfg_.hostname + "' listening on UDP/TCP :" + std::to_string(cfg_.port) + " (maxClients=" + std::to_string(cfg_.maxClients) + ")");
    return true;
}

void Server::Stop() {
    if (!running_.exchange(false)) return;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        ByteWriter w;
        w.WriteString("Server shutting down");
        for (auto& [id, p] : players_) {
            SendReliableTo(p, PacketType::Disconnect, w.Data());
        }
        players_.clear(); pedRates_.clear(); carRates_.clear();
        endpointToId_.clear();
    }

    loginPlayer_ = INVALID_PLAYER_ID;
    loginWork_ = {};
    resources_.Shutdown();
    http_.Stop();
    socket_.Close();
    UdpSocket::ShutdownPlatform();
    Logger::Log(LogLevel::Info, "Server", "Server stopped cleanly");
}

void Server::Tick() {
    if (!running_.load()) return;

    uint64_t nowMs = UdpSocket::NowMs();
    if (loginWork_.valid() && loginWork_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        int result = -1;
        try { result = loginWork_.get(); }
        catch (const std::exception&) { Logger::Log(LogLevel::Error, "Auth", "Account worker failed"); }
        auto id = loginPlayer_;
        loginPlayer_ = INVALID_PLAYER_ID;
        ConnectedPlayer p;
        if (id != INVALID_PLAYER_ID && GetPlayerSnapshot(id, p)) {
            Logger::Log(result < 0 ? LogLevel::Error : LogLevel::Info, "Auth",
                "verify player=" + std::to_string(id) + " result=" + std::to_string(result));
            if (result > 0) {
                {
                    std::lock_guard lock(mutex_);
                    players_.at(id).loginResult = result;
                }
                Activate(id, p.name);
            }
            TriggerClientEvent("ft_login:result", id, nlohmann::json::array({result}).dump());
        }
    }
    ProcessIncomingPackets(nowMs);
    http_.Poll();

    // Retransmit unacked reliable packets & prune timed-out peers
    std::vector<uint16_t> timedOut;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (nowMs - lastRetransmitMs_ >= 40) {
            lastRetransmitMs_ = nowMs;
            for (auto& [id, p] : players_) {
                auto retries = p.peer.CollectRetransmits(nowMs, 120);
                for (const auto& pkt : retries) {
                    socket_.SendTo(p.endpoint, pkt.data(), pkt.size());
                }
            }
        }

        for (const auto& [id, p] : players_) {
            if (p.peer.Failed() || nowMs - p.lastRecvMs > 18000) {
                timedOut.push_back(id);
            }
        }
    }

    for (uint16_t id : timedOut) {
        DisconnectPlayer(id, "Connection timed out");
    }

    // Check twice per source interval so the relay does not routinely skip a
    // 40 ms sample when the server tick lands just before its arrival.
    if (nowMs - lastSnapshotBroadcastMs_ >= 20) {
        lastSnapshotBroadcastMs_ = nowMs;
        std::lock_guard<std::mutex> lock(mutex_);

        // Periodically rebalance vehicle/ped/object authority on owner drift/timeout
        if (nowMs - lastRebalanceMs_ >= 250) {
            lastRebalanceMs_ = nowMs;
            auto migrated = repWorld_.RebalanceAuthority(nowMs);
            for (uint32_t nid : migrated) {
                const NetEntity* ne = repWorld_.Find(nid);
                if (!ne) continue;
                if (ne->type == NetEntityType::Vehicle) {
                    auto vit = vehicles_.find(ne->vehicle.entityId);
                    if (vit != vehicles_.end()) {
                        vit->second.ownerPlayerId = ne->ownerPlayerId;
                        PublishOwner(vit->second);
                    }
                }
                GameEventMessage ev{};
                ev.eventType = GameEventType::AuthorityChange;
                ev.netId = nid;
                ev.sourcePlayerId = ne->ownerPlayerId;
                ev.authorityEpoch = ne->authorityEpoch;
                ByteWriter ew;
                WriteGameEvent(ew, ev);
                for (auto& [pid, p] : players_) {
                    if (p.replication) SendReliableTo(p, PacketType::GameEvent, ew.Data());
                }
            }
        }

        // Legacy snapshot relay for non-replication peers (e.g. backwards-compatible clients/tests)
        bool anyLegacy = false;
        for (const auto& [pid, p] : players_) {
            if (!p.replication) { anyLegacy = true; break; }
        }
        if (anyLegacy) {
            for (const auto& [srcId, srcPlayer] : players_) {
                if (!srcPlayer.spawned) continue;
                auto st = srcPlayer.state;
                st.timestampMs = 0;
                ByteWriter canonical;
                canonical.WritePlayerState(st);
                auto due = pedRates_[srcId].Due(nowMs, canonical.Data(),
                    (uint64_t(st.weaponHash)<<32) | (uint64_t(st.animNameHash & 65535)<<16) | st.moveFlags);
                if (!due) continue;
                ByteWriter w;
                w.WritePlayerState(srcPlayer.state);
                for (auto& [dstId, dstPlayer] : players_) {
                    if (dstId != srcId && !dstPlayer.replication &&
                        dstPlayer.routingBucket == srcPlayer.routingBucket &&
                        (due & ((dstPlayer.state.position-st.position).LengthSq()>150.f*150.f ? 2 : 1))) {
                        QueueState(dstPlayer, PacketType::PlayerState, w.Data());
                    }
                }
            }
            for (const auto& [vid, veh] : vehicles_) {
                auto st = veh;
                st.timestampMs = 0;
                ByteWriter canonical;
                canonical.WriteVehicleState(st);
                auto due = carRates_[vid].Due(nowMs, canonical.Data(),
                    (uint64_t(st.doorOpenMask)<<40) | (uint64_t(st.ownerPlayerId)<<32) |
                    (uint64_t(st.tyreBurstMask)<<24) | (uint64_t(st.doorDamagedMask)<<16) | st.flags);
                if (!due) continue;
                ByteWriter w;
                w.WriteVehicleState(veh);
                const NetEntity* vEnt = repWorld_.Find(ReplicationWorld::VehicleNetId(vid));
                uint32_t vBucket = vEnt ? vEnt->routingBucket : 0;
                for (auto& [dstId, dstPlayer] : players_) {
                    if (dstPlayer.id != veh.ownerPlayerId && !dstPlayer.replication &&
                        dstPlayer.routingBucket == vBucket &&
                        (due & ((dstPlayer.state.position-veh.position).LengthSq()>220.f*220.f ? 2 : 1))) {
                        QueueState(dstPlayer, PacketType::VehicleState, w.Data());
                    }
                }
            }
            for (auto& [id, p] : players_) {
                if (p.batch.empty()) continue;
                SendUnreliableTo(p, PacketType::StateBatch, p.batch);
                p.batch.clear();
            }
        }

        // OneSync-style spatial relevance + SyncTree incremental delta replication for PF_REPLICATION peers
        ReplicationWorld::SyncOutput repOut;
        std::vector<uint8_t> cloneBatch;
        cloneBatch.reserve(MAX_PACKET_SIZE);
        for (auto& [id, p] : players_) {
            if (!p.replication || !p.spawned) continue;
            repWorld_.BuildClientSync(id, nowMs, repOut);
            for (const auto& c : repOut.reliableCreates) {
                SendReliableTo(p, PacketType::CloneCreate, c);
                if (c.size() >= 5) {
                    uint32_t createdNid = 0;
                    std::memcpy(&createdNid, c.data() + 1, 4);
                    auto bagIt = stateBags_.find("entity:" + std::to_string(createdNid));
                    if (bagIt != stateBags_.end()) {
                        for (const auto& [k, v] : bagIt->second) {
                            ByteWriter sb;
                            sb.WriteString(bagIt->first, 64);
                            sb.WriteString(k, 64);
                            sb.WriteString(v, 2048);
                            sb.WriteU8(1);
                            SendReliableTo(p, PacketType::StateBagUpdate, sb.Data());
                        }
                    }
                    if (c[0] == static_cast<uint8_t>(NetEntityType::Player)) {
                        uint16_t createdPid = static_cast<uint16_t>(createdNid & 0xFFFFu);
                        auto pBagIt = stateBags_.find("player:" + std::to_string(createdPid));
                        if (pBagIt != stateBags_.end()) {
                            for (const auto& [k, v] : pBagIt->second) {
                                ByteWriter sb;
                                sb.WriteString(pBagIt->first, 64);
                                sb.WriteString(k, 64);
                                sb.WriteString(v, 2048);
                                sb.WriteU8(1);
                                SendReliableTo(p, PacketType::StateBagUpdate, sb.Data());
                            }
                        }
                    }
                }
            }
            for (const auto& r : repOut.reliableRemoves) {
                SendReliableTo(p, PacketType::CloneRemove, r);
            }
            cloneBatch.clear();
            for (const auto& d : repOut.deltaRecords) {
                if (d.size() > 0xFFFF) continue;
                if (sizeof(PacketHeader) + cloneBatch.size() + 2 + d.size() > MAX_PACKET_SIZE) {
                    if (!cloneBatch.empty()) {
                        SendUnreliableTo(p, PacketType::CloneBatch, cloneBatch);
                        cloneBatch.clear();
                    }
                }
                uint16_t len = static_cast<uint16_t>(d.size());
                cloneBatch.push_back(static_cast<uint8_t>(len & 0xFF));
                cloneBatch.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
                cloneBatch.insert(cloneBatch.end(), d.begin(), d.end());
            }
            if (!cloneBatch.empty()) {
                SendUnreliableTo(p, PacketType::CloneBatch, cloneBatch);
            }
        }
    }

    // Periodically re-broadcast world time/weather so late-spawned clients stay locked in sync
    if (nowMs - lastWorldSyncMs_ >= 15000) {
        lastWorldSyncMs_ = nowMs;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!players_.empty()) {
            ByteWriter ws;
            WriteWorldState(ws, UdpSocket::NowMs());
            for (auto& [id, p] : players_) {
                SendReliableTo(p, PacketType::WorldSync, ws.Data());
            }
        }
    }

    resources_.Tick(nowMs);
    if (!sampleStart_) sampleStart_=nowMs;
    ++tickCount_;
    if (nowMs-sampleStart_>=5000) {
        std::lock_guard lock(mutex_);
        auto elapsed=nowMs-sampleStart_;
        const auto& rm = repWorld_.Metrics();
        Logger::Log(LogLevel::Info,"Sync","tickHz="+std::to_string(tickCount_*1000/elapsed)+
            " players="+std::to_string(players_.size())+" vehicles="+std::to_string(vehicles_.size())+
            " repEntities="+std::to_string(repWorld_.EntityCount())+
            " repRatio="+std::to_string(static_cast<int>(rm.CompressionRatio()*100))+"%"+
            " repCpuUs="+std::to_string(rm.lastTickCpuUs)+
            " snapshotPacketsPerSec="+std::to_string(windowSnapshots_*1000/elapsed)+
            " snapshotBytesPerSec="+std::to_string(windowBytes_*1000/elapsed));
        sampleStart_=nowMs;
        tickCount_=windowBytes_=windowSnapshots_=0;
    }
}

void Server::ProcessIncomingPackets(uint64_t nowMs) {
    uint8_t buf[MAX_PACKET_SIZE];
    Endpoint src;
    for (int iter = 0; iter < 512; ++iter) {
        int n = socket_.RecvFrom(src, buf, sizeof(buf));
        if (n <= 0) break;

        if (static_cast<size_t>(n) < sizeof(PacketHeader)) continue;
        PacketHeader hdr{};
        std::memcpy(&hdr, buf, sizeof(hdr));
        if (!ValidateHeader(hdr, static_cast<size_t>(n))) continue;

        HandlePacket(src, hdr, buf + sizeof(PacketHeader), hdr.payloadSize, nowMs);
    }
}

void Server::HandlePacket(const Endpoint& src, const PacketHeader& hdr, const uint8_t* payload, size_t payloadLen, uint64_t nowMs) {
    auto type = static_cast<PacketType>(hdr.type);

    if (type == PacketType::HandshakeReq) {
        ByteReader r(payload, payloadLen);
        std::string playerName = r.ReadString(64);
        std::string password = r.ReadString(64);
        std::string gameVersion = r.ReadString(32);
        if (!r.Ok() || playerName.empty()) return;

        std::string fullEp = src.ToString();
        std::string ipOnly = fullEp.substr(0, fullEp.find(':'));

        uint16_t assignedId = INVALID_PLAYER_ID;
        std::vector<ConnectedPlayer> existingPlayers;
        std::vector<VehicleStateSnapshot> existingVehicles;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (playerName.find_first_of("/\\:*?\"<>|") != std::string::npos ||
                playerName.back() == '.' || playerName.back() == ' ' ||
                std::any_of(playerName.begin(), playerName.end(), [](unsigned char c){ return c < 32; }) ||
                !ValidUtf8(playerName) || !ValidUtf8(gameVersion) ||
                (loginRequired_ && std::any_of(players_.begin(), players_.end(), [&](const auto& item) {
                    return !(item.second.endpoint == src) && _stricmp(item.second.name.c_str(), playerName.c_str()) == 0;
                }))) {
                ByteWriter rej;
                rej.WriteU8(0);
                rej.WriteU16(INVALID_PLAYER_ID);
                rej.WriteString("Invalid or unavailable player name");
                auto pkt = BuildPacket(PacketType::HandshakeAck, PF_RELIABLE, 1, hdr.seq, rej.Data());
                socket_.SendTo(src, pkt.data(), pkt.size());
                return;
            }
            if (bannedIps_.count(ipOnly)) {
                ByteWriter rej;
                rej.WriteU8(0);
                rej.WriteU16(INVALID_PLAYER_ID);
                rej.WriteString("Banned from this server");
                auto pkt = BuildPacket(PacketType::HandshakeAck, PF_RELIABLE, 1, hdr.seq, rej.Data());
                socket_.SendTo(src, pkt.data(), pkt.size());
                return;
            }
            if (!cfg_.password.empty() && password != cfg_.password) {
                ByteWriter rej;
                rej.WriteU8(0);
                rej.WriteU16(INVALID_PLAYER_ID);
                rej.WriteString("Invalid server password");
                auto pkt = BuildPacket(PacketType::HandshakeAck, PF_RELIABLE, 1, hdr.seq, rej.Data());
                socket_.SendTo(src, pkt.data(), pkt.size());
                return;
            }
            if (endpointToId_.count(src)) {
                // A retransmitted request only needs another acknowledgement.
                auto& p = players_.at(endpointToId_.at(src));
                ByteWriter ack;
                ack.WriteU8(1);
                ack.WriteU16(p.id);
                ack.WriteString(cfg_.hostname);
                SendReliableTo(p, PacketType::HandshakeAck, ack.Data());
                return;
            } else {
                if (players_.size() >= cfg_.maxClients) {
                    ByteWriter rej;
                    rej.WriteU8(0);
                    rej.WriteU16(INVALID_PLAYER_ID);
                    rej.WriteString("Server is full");
                    auto pkt = BuildPacket(PacketType::HandshakeAck, PF_RELIABLE, 1, hdr.seq, rej.Data());
                    socket_.SendTo(src, pkt.data(), pkt.size());
                    return;
                }
                while (players_.count(nextPlayerId_) || nextPlayerId_ == INVALID_PLAYER_ID) {
                    nextPlayerId_++;
                }
                assignedId = nextPlayerId_++;

                ConnectedPlayer cp;
                cp.id = assignedId;
                cp.endpoint = src;
                cp.name = playerName;
                cp.ipString = ipOnly;
                cp.connectedAtMs = nowMs;
                cp.lastRecvMs = nowMs;
                cp.rateWindowStartMs = nowMs;
                cp.state.playerId = assignedId;
                cp.state.position = {0.0f, 0.0f, 0.0f}; // Remain unspawned until client enters Liberty City
                cp.state.health = 100.0f;
                cp.spawned = false;
                if ((hdr.flags & PF_ORDERED) && hdr.seq == 1) cp.peer.UseOrdered();
                cp.batches = cp.peer.Ordered() && (hdr.flags & PF_BATCH);
                cp.replication = cp.peer.Ordered() && (hdr.flags & PF_REPLICATION);
                cp.peer.AcceptIncomingReliable(hdr.seq);
                if (cfg_.adminPermissions.count(playerName)) cp.permissionLevel = cfg_.adminPermissions[playerName];
                else if (cfg_.adminPermissions.count(ipOnly)) cp.permissionLevel = cfg_.adminPermissions[ipOnly];

                for (const auto& [eid, ep] : players_) {
                    if (!loginRequired_ || ep.loginResult) existingPlayers.push_back(ep);
                }
                for (const auto& [vid, vs] : vehicles_) existingVehicles.push_back(vs);

                players_[assignedId] = cp;
                endpointToId_[src] = assignedId;
                if (cp.replication) repWorld_.AddClient(assignedId);
            }
        }

        if (loginRequired_) {
            resources_.DispatchServerEvent("fourm:admission", assignedId, "[]");
            ConnectedPlayer admitted;
            if (!GetPlayerSnapshot(assignedId, admitted)) return;
        }
        // Send HandshakeAck
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = players_.find(assignedId);
            if (it != players_.end()) {
                ByteWriter ack;
                ack.WriteU8(1);
                ack.WriteU16(assignedId);
                ack.WriteString(cfg_.hostname);
                SendReliableTo(it->second, PacketType::HandshakeAck, ack.Data());

                // Sync world time/weather
                ByteWriter ws;
                WriteWorldState(ws, UdpSocket::NowMs());
                SendReliableTo(it->second, PacketType::WorldSync, ws.Data());

                // Send existing players to newly joined client
                for (const auto& ep : existingPlayers) {
                    ByteWriter pw;
                    pw.WriteU16(ep.id);
                    pw.WriteString(ep.name);
                    pw.WritePlayerState(ep.state);
                    SendReliableTo(it->second, PacketType::PlayerJoin, pw.Data());
                }

                // Send existing vehicles
                for (const auto& vs : existingVehicles) {
                    ByteWriter vw;
                    vw.WriteVehicleState(vs);
                    SendReliableTo(it->second, PacketType::VehicleCreate, vw.Data());
                }

                // Send initial replicated State Bags snapshot ("global" + matching-bucket "player:")
                // ("entity:" bags stream dynamically via SpatialGrid on CloneCreate)
                for (const auto& [bagName, kvMap] : stateBags_) {
                    if (bagName.rfind("entity:", 0) == 0) continue;
                    if (bagName.rfind("player:", 0) == 0) {
                        try {
                            uint16_t bPid = static_cast<uint16_t>(std::stoul(bagName.substr(7)));
                            auto bIt = players_.find(bPid);
                            if (bIt != players_.end() && bIt->second.routingBucket != it->second.routingBucket) continue;
                        } catch (...) { continue; }
                    }
                    for (const auto& [key, valJson] : kvMap) {
                        ByteWriter sb;
                        sb.WriteString(bagName, 64);
                        sb.WriteString(key, 64);
                        sb.WriteString(valJson, 2048);
                        sb.WriteU8(1);
                        SendReliableTo(it->second, PacketType::StateBagUpdate, sb.Data());
                    }
                }

            }
        }

        Logger::Log(LogLevel::Info, "Connect", "Player '" + playerName + "' (ID=" + std::to_string(assignedId) + ", " + fullEp + ", GTA=" + gameVersion + ") joined");
        if (!loginRequired_) Activate(assignedId, playerName);
        return;
    }

    uint16_t senderId = INVALID_PLAYER_ID;
    bool signedIn = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto epIt = endpointToId_.find(src);
        if (epIt == endpointToId_.end()) return;
        senderId = epIt->second;

        auto pIt = players_.find(senderId);
        if (pIt == players_.end()) return;
        ConnectedPlayer& p = pIt->second;
        signedIn = p.loginResult > 0;

        // Per-client packet rate limiter (max 250 packets/sec)
        if (nowMs - p.rateWindowStartMs >= 1000) {
            p.rateWindowStartMs = nowMs;
            p.packetsThisSecond = 0;
        }
        if (++p.packetsThisSecond > 250) {
            return;
        }

        p.lastRecvMs = nowMs;
        p.peer.ProcessIncomingAck(hdr.ack, nowMs);

        if (type == PacketType::Heartbeat && !(hdr.flags & PF_RELIABLE)) {
            auto reply = BuildPacket(PacketType::Ack, PF_NONE, 0, p.peer.LastRemoteSeq(), {});
            socket_.SendTo(p.endpoint, reply.data(), reply.size());
            return;
        }
        if (p.peer.Ordered() && !(hdr.flags & PF_RELIABLE) && type != PacketType::Ack &&
            type != PacketType::Heartbeat && type != PacketType::PlayerState && type != PacketType::VehicleState) return;
        if (hdr.flags & PF_RELIABLE) {
            if (!p.peer.AcceptIncomingReliable(hdr.seq)) {
                // Duplicate reliable: send ACK anyway
                auto ackPkt = BuildPacket(PacketType::Ack, PF_NONE, 0, p.peer.LastRemoteSeq(), {});
                socket_.SendTo(p.endpoint, ackPkt.data(), ackPkt.size());
                return;
            }
            auto ackPkt = BuildPacket(PacketType::Ack, PF_NONE, 0, p.peer.LastRemoteSeq(), {});
            socket_.SendTo(p.endpoint, ackPkt.data(), ackPkt.size());
        } else if (hdr.flags & PF_SEQUENCED) {
            if (!p.peer.AcceptIncomingUnreliable(hdr.seq)) {
                return;
            }
        }
    }

    if (type == PacketType::Ack || type == PacketType::Heartbeat) {
        return;
    }

    if (type == PacketType::Disconnect) {
        DisconnectPlayer(senderId, "Disconnected");
        return;
    }

    if (loginRequired_) {
        if (type == PacketType::NetEvent) {
            ByteReader input(payload, payloadLen);
            auto event = input.ReadString(128);
            auto body = input.ReadString(1300);
            if (!input.Ok()) return;
            if (event == "ft_login:QuitServer") {
                DisconnectPlayer(senderId, "Logged out");
                return;
            }
            if (event == "ft_login:submit") {
                ConnectedPlayer player;
                if (!GetPlayerSnapshot(senderId, player)) return;
                if (player.loginResult > 0) {
                    TriggerClientEvent("ft_login:result", senderId, nlohmann::json::array({player.loginResult}).dump());
                    return;
                }
                auto args = nlohmann::json::parse(body, nullptr, false);
                if (!args.is_array() || args.size() != 1 || !args[0].is_string() || args[0] == "") {
                    TriggerClientEvent("ft_login:result", senderId, "[0]");
                } else if (loginWork_.valid() || nowMs < player.nextLoginMs) {
                    if (loginPlayer_ != senderId) TriggerClientEvent("ft_login:result", senderId, "[-2]");
                } else {
                    try {
                        loginWork_ = std::async(std::launch::async, CheckAccount, player.name, args[0].get<std::string>());
                        loginPlayer_ = senderId;
                        std::lock_guard lock(mutex_);
                        players_.at(senderId).nextLoginMs = nowMs + 750;
                    } catch (const std::exception&) {
                        Logger::Log(LogLevel::Error, "Auth", "Could not start account worker");
                        TriggerClientEvent("ft_login:result", senderId, "[-1]");
                    }
                }
                return;
            }
        }
        if (!signedIn) return;
    }

    if (type == PacketType::PlayerSpawn) {
        ByteReader r(payload, payloadLen);
        PlayerStateSnapshot st = r.ReadPlayerState();
        if (!r.Ok() || !ValidPlayerState(st)) return;
        st.playerId = senderId;

        std::string pName;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = players_.find(senderId);
            if (it == players_.end()) return;
            it->second.spawned = true;
            // Only reliable seat transitions can change occupancy.
            st.vehicleId = it->second.state.vehicleId;
            st.seatIndex = it->second.state.seatIndex;
            it->second.state = st;
            RecordPlayerSample(it->second, nowMs);
            pName = it->second.name;
            repWorld_.UpsertPlayer(senderId, st, nowMs);

            ByteWriter sw;
            sw.WritePlayerState(st);
            for (auto& [oid, op] : players_) {
                if (oid != senderId) {
                    SendReliableTo(op, PacketType::PlayerSpawn, sw.Data());
                }
            }
            // Re-sync world time/weather once the client finishes entering Liberty City
            ByteWriter ws;
            WriteWorldState(ws, UdpSocket::NowMs());
            SendReliableTo(it->second, PacketType::WorldSync, ws.Data());
        }
        Logger::Log(LogLevel::Info, "Spawn",
                    "Player '" + pName + "' (ID=" + std::to_string(senderId) + ") spawned at (" +
                    std::to_string(st.position.x) + ", " + std::to_string(st.position.y) + ", " +
                    std::to_string(st.position.z) + ") model=0x" + HexU32(st.modelHash));
        resources_.DispatchServerEvent("playerSpawned", senderId, "[]");
        return;
    }

    if (type == PacketType::PlayerState) {
        ByteReader r(payload, payloadLen);
        PlayerStateSnapshot st = r.ReadPlayerState();
        if (!r.Ok() || !ValidPlayerState(st)) return;
        st.playerId = senderId; // Enforce authoritative player ID

        bool becameDead = false;
        std::string pName;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = players_.find(senderId);
            if (it != players_.end()) {
                bool wasDead = (it->second.state.moveFlags & PMF_DEAD) != 0 || it->second.state.health <= 0.0f;
                bool isDead = (st.moveFlags & PMF_DEAD) != 0 || st.health <= 0.0f;
                becameDead = (!wasDead && isDead);
                pName = it->second.name;
                it->second.spawned = true;
                // Only reliable seat transitions can change occupancy.
                st.vehicleId = it->second.state.vehicleId;
                st.seatIndex = it->second.state.seatIndex;
                if (st.vehicleId == INVALID_ENTITY_ID) st.moveFlags &= ~PMF_IN_VEHICLE;
                else st.moveFlags |= PMF_IN_VEHICLE;
                it->second.state = st;
                RecordPlayerSample(it->second, nowMs);
                uint16_t dirty = PSG_NONE;
                repWorld_.ApplyPlayerUpdate(senderId, st, nowMs, dirty);
            }
        }
        if (becameDead) {
            Logger::Log(LogLevel::Info, "Combat", "Player '" + pName + "' (ID=" + std::to_string(senderId) + ") died");
        }
        return;
    }

    if (type == PacketType::VehicleCreate) {
        ByteReader r(payload, payloadLen);
        VehicleStateSnapshot vs = r.ReadVehicleState();
        if (!r.Ok() || !ValidVehicleState(vs)) return;
        if (!IsFiniteQuat(vs.quaternion)) vs.quaternion = {0.0f, 0.0f, 0.0f, 1.0f};
        else vs.quaternion = vs.quaternion.Normalized();
        uint32_t eid = INVALID_ENTITY_ID;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto lastCr = lastVehCreateMs_.find(senderId);
            if (lastCr != lastVehCreateMs_.end() && nowMs - lastCr->second < 350) {
                return;
            }
            size_t ownedCount = 0;
            for (const auto& [vid, cur] : vehicles_) {
                if (cur.ownerPlayerId == senderId) ++ownedCount;
            }
            if (ownedCount >= 16) {
                Logger::Log(LogLevel::Warn, "Security", "Rejected VehicleCreate from player=" + std::to_string(senderId) + " (owned limit reached)");
                return;
            }
            lastVehCreateMs_[senderId] = nowMs;
            eid = nextEntityId_++;
            vs.entityId = eid;
            vs.ownerPlayerId = senderId;
            vs.driverPlayerId = senderId;
            vs.timestampMs = static_cast<uint32_t>(nowMs);
            auto& creator = players_.at(senderId);
            ReleaseSeat(creator);
            creator.state.vehicleId = eid;
            creator.state.seatIndex = 0;
            vehicles_[eid] = vs;
            repWorld_.UpsertVehicle(eid, vs, nowMs);

            ByteWriter vw;
            vw.WriteVehicleState(vs);
            for (auto& [oid, op] : players_) {
                SendReliableTo(op, PacketType::VehicleCreate, vw.Data());
            }
        }
        Logger::Log(LogLevel::Info, "Vehicle",
                    "Player ID=" + std::to_string(senderId) + " created vehicle ID=" + std::to_string(eid) +
                    " model=0x" + HexU32(vs.modelHash) +
                    " colors=(" + std::to_string(vs.colorPrimary) + "," + std::to_string(vs.colorSecondary) +
                    "," + std::to_string(vs.colorExtra1) + "," + std::to_string(vs.colorExtra2) + ")" +
                    " at (" + std::to_string(vs.position.x) + ", " + std::to_string(vs.position.y) + ", " +
                    std::to_string(vs.position.z) + ")");
        return;
    }

    if (type == PacketType::VehicleDestroy) {
        ByteReader r(payload, payloadLen);
        uint32_t vehId = r.ReadU32();
        if (!r.Ok()) return;
        bool removed = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto vit = vehicles_.find(vehId);
            if (vit != vehicles_.end() &&
                (vit->second.ownerPlayerId == senderId || vit->second.ownerPlayerId == INVALID_PLAYER_ID)) {
                for (auto& [id, player] : players_) {
                    if (player.state.vehicleId == vehId) {
                        player.state.vehicleId = INVALID_ENTITY_ID;
                        player.state.seatIndex = -1;
                    }
                }
                carRates_.erase(vit->first);
                vehicles_.erase(vit);
                repWorld_.RemoveEntity(ReplicationWorld::VehicleNetId(vehId));
                removed = true;
                ByteWriter dw;
                dw.WriteU32(vehId);
                for (auto& [oid, op] : players_) {
                    SendReliableTo(op, PacketType::VehicleDestroy, dw.Data());
                }
            }
        }
        if (removed) {
            Logger::Log(LogLevel::Info, "Vehicle", "Player ID=" + std::to_string(senderId) + " destroyed vehicle ID=" + std::to_string(vehId));
        }
        return;
    }

    if (type == PacketType::VehicleState) {
        ByteReader r(payload, payloadLen);
        VehicleStateSnapshot vs = r.ReadVehicleState();
        if (!r.Ok() || !ValidVehicleState(vs)) return;
        if (!IsFiniteQuat(vs.quaternion)) vs.quaternion = {0.0f, 0.0f, 0.0f, 1.0f};
        else vs.quaternion = vs.quaternion.Normalized();
        std::lock_guard<std::mutex> lock(mutex_);
        auto vit = vehicles_.find(vs.entityId);
        if (vit != vehicles_.end()) {
            auto& dst = vit->second;
            if (dst.ownerPlayerId == senderId) {
                dst.position = vs.position;
                dst.rotation = vs.rotation;
                dst.quaternion = vs.quaternion;
                dst.velocity = vs.velocity;
                dst.angularVelocity = vs.angularVelocity;
                dst.health = vs.health;
                dst.engineHealth = vs.engineHealth;
                dst.steeringAngle = vs.steeringAngle;
                dst.throttle = vs.throttle;
                dst.brake = vs.brake;
                dst.colorPrimary = vs.colorPrimary;
                dst.colorSecondary = vs.colorSecondary;
                dst.colorExtra1 = vs.colorExtra1;
                dst.colorExtra2 = vs.colorExtra2;
                dst.doorOpenMask = vs.doorOpenMask;
                dst.doorDamagedMask = vs.doorDamagedMask;
                std::memcpy(dst.doorAngle, vs.doorAngle, sizeof(dst.doorAngle));
                dst.tyreBurstMask = vs.tyreBurstMask;
                dst.lockStatus = vs.lockStatus;
                dst.flags = vs.flags;
                dst.windowBrokenMask = vs.windowBrokenMask;
                dst.extrasMask = vs.extrasMask;
                dst.livery = vs.livery;
                dst.dirtLevel = vs.dirtLevel;
                dst.radioStation = vs.radioStation;
                dst.timestampMs = carRates_[vs.entityId].Stamp(dst.timestampMs, vs.timestampMs,
                                                               static_cast<uint32_t>(nowMs));
                uint16_t vdirty = VSG_NONE;
                repWorld_.ApplyVehicleUpdate(senderId, dst, nowMs, vdirty);
            } else if (dst.ownerPlayerId == INVALID_PLAYER_ID) {
                auto pit = players_.find(senderId);
                if (pit != players_.end() && (pit->second.state.position - dst.position).LengthSq() < 49.0f) {
                    if (dst.doorOpenMask != vs.doorOpenMask || dst.doorDamagedMask != vs.doorDamagedMask ||
                        std::memcmp(dst.doorAngle, vs.doorAngle, sizeof(dst.doorAngle)) != 0) {
                        dst.doorOpenMask = vs.doorOpenMask;
                        dst.doorDamagedMask = vs.doorDamagedMask;
                        std::memcpy(dst.doorAngle, vs.doorAngle, sizeof(dst.doorAngle));
                        dst.timestampMs = carRates_[vs.entityId].Stamp(dst.timestampMs, vs.timestampMs,
                                                                       static_cast<uint32_t>(nowMs));
                        repWorld_.UpsertVehicle(vs.entityId, dst, nowMs);
                    }
                }
            }
        }
        return;
    }

    if (type == PacketType::PlayerEnterVeh) {
        ByteReader r(payload, payloadLen);
        uint32_t vehId = r.ReadU32();
        int8_t seat = r.ReadI8();
        if (!r.Ok()) return;
        std::lock_guard<std::mutex> lock(mutex_);
        auto pit = players_.find(senderId);
        auto vit = vehicles_.find(vehId);
        if (pit != players_.end() && vit != vehicles_.end()) {
            if (seat < 0 || seat > 15) return;
            if (seat == 0 && vit->second.driverPlayerId != INVALID_PLAYER_ID &&
                vit->second.driverPlayerId != senderId) return;
            for (const auto& [id, p] : players_) {
                if (id != senderId && p.state.vehicleId == vehId && p.state.seatIndex == seat) return;
            }
            ReleaseSeat(pit->second);
            pit->second.state.vehicleId = vehId;
            pit->second.state.moveFlags |= PMF_IN_VEHICLE;
            pit->second.state.seatIndex = seat;
            if (vit->second.ownerPlayerId == INVALID_PLAYER_ID) vit->second.ownerPlayerId = senderId;
            if (seat == 0) {
                vit->second.driverPlayerId = senderId;
                vit->second.ownerPlayerId = senderId;
            }
            ByteWriter w;
            w.WriteU16(senderId);
            w.WriteU32(vehId);
            w.WriteI8(seat);
            PublishOwner(vit->second);
            repWorld_.UpsertPlayer(senderId, pit->second.state, nowMs);
            repWorld_.UpsertVehicle(vehId, vit->second, nowMs);
            repWorld_.TransferAuthority(ReplicationWorld::VehicleNetId(vehId), vit->second.ownerPlayerId, nowMs);
            for (auto& [oid, op] : players_) {
                if (oid != senderId) SendReliableTo(op, PacketType::PlayerEnterVeh, w.Data());
            }
        }
        Logger::Log(LogLevel::Info, "Vehicle", "Player ID=" + std::to_string(senderId) + " entered vehicle ID=" + std::to_string(vehId) + " seat=" + std::to_string(seat));
        return;
    }

    if (type == PacketType::PlayerExitVeh) {
        uint32_t vehId = INVALID_ENTITY_ID;
        uint16_t newOwner = INVALID_PLAYER_ID;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto pit = players_.find(senderId);
            if (pit != players_.end()) {
                vehId = pit->second.state.vehicleId;
                ReleaseSeat(pit->second);
                repWorld_.UpsertPlayer(senderId, pit->second.state, nowMs);
                auto vit = vehicles_.find(vehId);
                if (vit != vehicles_.end()) {
                    newOwner = vit->second.ownerPlayerId;
                    repWorld_.UpsertVehicle(vehId, vit->second, nowMs);
                    repWorld_.TransferAuthority(ReplicationWorld::VehicleNetId(vehId), newOwner, nowMs);
                }
                ByteWriter w;
                w.WriteU16(senderId);
                w.WriteU32(vehId);
                for (auto& [oid, op] : players_) {
                    if (oid != senderId) SendReliableTo(op, PacketType::PlayerExitVeh, w.Data());
                }
            }
        }
        if (vehId != INVALID_ENTITY_ID) {
            Logger::Log(LogLevel::Info, "Vehicle", "Player ID=" + std::to_string(senderId) +
                        " exited vehicle ID=" + std::to_string(vehId) +
                        " newOwner=" + (newOwner == INVALID_PLAYER_ID ? std::string("none") : std::to_string(newOwner)));
        }
        return;
    }

    if (type == PacketType::ChatMessage) {
        ByteReader r(payload, payloadLen);
        std::string msg = r.ReadString(256);
        if (!r.Ok() || msg.empty() || !ValidUtf8(msg)) return;

        std::string senderName;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto pit = players_.find(senderId);
            if (pit == players_.end()) return;
            senderName = pit->second.name;
        }

        if (msg[0] == '/') {
            nlohmann::json evArgs = nlohmann::json::array({senderId, senderName, msg});
            bool canceled = resources_.DispatchServerEvent("chatMessage", senderId, evArgs.dump());
            std::istringstream iss(msg.substr(1));
            std::string cmd;
            iss >> cmd;
            std::vector<std::string> args;
            std::string a;
            while (iss >> a) args.push_back(a);
            bool cmdHandled = resources_.ExecuteCommand(senderId, cmd, args);
            if (!canceled && !cmdHandled) {
                BroadcastChat("System", "Unknown command: /" + cmd, senderId);
            }
        } else {
            nlohmann::json evArgs = nlohmann::json::array({senderId, senderName, msg});
            bool canceled = resources_.DispatchServerEvent("chatMessage", senderId, evArgs.dump());
            if (!canceled) {
                Logger::Log(LogLevel::Info, "Chat", senderName + ": " + msg);
                BroadcastChat(senderName, msg);
            }
        }
        return;
    }

    if (type == PacketType::WeaponFire) {
        ByteReader r(payload, payloadLen);
        Vec3 muzzle = r.ReadVec3();
        Vec3 target = r.ReadVec3();
        uint32_t weaponHash = r.ReadU32();
        if (!r.Ok() || !IsFiniteVec3(muzzle) || !IsFiniteVec3(target) || !weaponHash ||
            (target-muzzle).Length() > 2000.f) return;
        ByteWriter w;
        w.WriteU16(senderId);
        w.WriteVec3(muzzle);
        w.WriteVec3(target);
        w.WriteU32(weaponHash);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = players_.find(senderId);
            if (it == players_.end()) return;
            auto& p = it->second;
            if (!p.spawned || p.state.health <= 0 || (p.state.moveFlags & PMF_DEAD) ||
                (p.state.position-muzzle).Length() > 12.f || nowMs-p.lastShotMs < 25) return;
            p.lastShotMs = nowMs;
            std::erase_if(p.recentShots, [&](const ConnectedPlayer::RecentShot& s) {
                return nowMs > s.serverMs + 600;
            });
            p.recentShots.push_back({nowMs, muzzle, target, weaponHash});
            for (auto& [oid, op] : players_) {
                if (oid != senderId && op.routingBucket == p.routingBucket) {
                    SendReliableTo(op, PacketType::WeaponFire, w.Data());
                }
            }
        }
        Logger::Log(LogLevel::Debug, "Combat", "WeaponFire player=" + std::to_string(senderId) + " weapon=" + std::to_string(weaponHash));
        return;
    }

    if (type == PacketType::PlayerDamage) {
        ByteReader r(payload, payloadLen);
        uint16_t victimId = r.ReadU16();
        float damage = r.ReadF32();
        uint32_t weaponHash = r.ReadU32();
        if (!r.Ok() || !std::isfinite(damage) || damage < 0.0f || damage > 1000.0f) return;
        uint8_t hitKind = 0; // 1=melee, 2=bullet, 3=vehicle
        Vec3 impulse{};
        if (r.Remaining() >= 13) {
            hitKind = r.ReadU8();
            impulse = r.ReadVec3();
            if (!r.Ok() || !IsFiniteVec3(impulse) || impulse.LengthSq() > 400.0f * 400.0f) return;
        }

        // Client reports are hints only. Never apply or broadcast arbitrary health deltas.
        nlohmann::json dmgArgs = nlohmann::json::array({senderId, victimId, damage, weaponHash});
        resources_.DispatchServerEvent("playerDamageReport", senderId, dmgArgs.dump());

        if (hitKind >= 1 && hitKind <= 3 && damage > 0.0f && damage <= 60.0f && senderId != victimId) {
            std::lock_guard<std::mutex> lock(mutex_);
            auto sIt = players_.find(senderId);
            auto vIt = players_.find(victimId);
            if (sIt != players_.end() && vIt != players_.end()) {
                const auto& sp = sIt->second;
                const auto& vp = vIt->second;
                if (sp.spawned && vp.spawned &&
                    sp.routingBucket == vp.routingBucket &&
                    sp.state.health > 0.0f && !(sp.state.moveFlags & PMF_DEAD) &&
                    vp.state.health > 0.0f && !(vp.state.moveFlags & PMF_DEAD)) {
                    uint64_t halfRtt = std::min<uint64_t>(500, sp.peer.GetRttMs() / 2);
                    uint64_t evalMs = (nowMs > halfRtt) ? (nowMs - halfRtt) : 0;
                    Vec3 spHist = sp.state.position;
                    Vec3 vpHist = vp.state.position;
                    SamplePlayerAtTime(sp, evalMs, spHist);
                    SamplePlayerAtTime(vp, evalMs, vpHist);

                    float maxDist = (hitKind == 1) ? 6.5f : (hitKind == 3 ? 16.0f : 220.0f);
                    float dSqNow = (sp.state.position - vp.state.position).LengthSq();
                    float dSqHist = (spHist - vpHist).LengthSq();
                    bool distOk = (dSqNow <= maxDist * maxDist) || (dSqHist <= maxDist * maxDist);

                    bool rayOk = true;
                    if (hitKind == 2 && !sp.recentShots.empty()) {
                        rayOk = false;
                        Vec3 vCenterNow = vp.state.position + Vec3{0.0f, 0.0f, 0.9f};
                        Vec3 vCenterHist = vpHist + Vec3{0.0f, 0.0f, 0.9f};
                        for (const auto& shot : sp.recentShots) {
                            if (nowMs > shot.serverMs + 500) continue;
                            float s1 = DistancePointToSegmentSq(vCenterHist, shot.muzzle, shot.target);
                            float s2 = DistancePointToSegmentSq(vCenterNow, shot.muzzle, shot.target);
                            if (std::min(s1, s2) <= 3.5f * 3.5f) {
                                rayOk = true;
                                break;
                            }
                        }
                        if (!rayOk) {
                            ++repWorld_.MutableMetrics().rejectedStaleUpdates;
                        }
                    }

                    uint32_t pairKey = (static_cast<uint32_t>(senderId) << 16) | victimId;
                    uint64_t minGapMs = (hitKind == 2) ? 60 : 220;
                    auto lastIt = lastImpactPairMs_.find(pairKey);
                    if (distOk && rayOk && (lastIt == lastImpactPairMs_.end() || nowMs - lastIt->second >= minGapMs)) {
                        lastImpactPairMs_[pairKey] = nowMs;
                        ByteWriter fw;
                        fw.WriteU16(senderId);
                        fw.WriteF32(damage);
                        fw.WriteU32(weaponHash);
                        fw.WriteU8(hitKind);
                        fw.WriteVec3(impulse);
                        SendReliableTo(vIt->second, PacketType::PlayerDamage, fw.Data());
                    }
                }
            }
        }
        return;
    }

    if (type == PacketType::NetEvent) {
        ByteReader r(payload, payloadLen);
        std::string eventName = r.ReadString(128);
        std::string jsonArgs = r.ReadString(1300);
        if (!r.Ok() || eventName.empty() || !ValidUtf8(eventName)) return;
        if (eventName == "playerDamage" || eventName == "playerDamageReport" || eventName == "fourm:admission" || eventName == "playerActivated" || eventName == "playerJoining" || eventName == "playerDropped" ||
            eventName == "playerSpawned" || eventName == "onResourceStart") return;
        resources_.DispatchServerEvent(eventName, senderId, jsonArgs);
        return;
    }

    if (type == PacketType::GameEvent) {
        ByteReader r(payload, payloadLen);
        GameEventMessage ev{};
        if (!ReadGameEvent(r, ev) || r.Remaining() != 0) return;
        ev.sourcePlayerId = senderId;
        std::lock_guard<std::mutex> lock(mutex_);
        auto srcIt = players_.find(senderId);
        const Vec3 srcPos = (srcIt != players_.end()) ? srcIt->second.state.position : Vec3{};
        if (ev.eventType == GameEventType::Explosion) {
            if (!IsFiniteVec3(ev.vecA) || !std::isfinite(ev.valueA) ||
                (srcIt != players_.end() && (ev.vecA - srcPos).LengthSq() > 160.0f * 160.0f)) {
                ++repWorld_.MutableMetrics().rejectedStaleUpdates;
                return;
            }
            ev.valueA = std::clamp(ev.valueA, 0.5f, 25.0f);
            std::erase_if(recentExplosions_, [&](const RecentExplosion& rx) { return nowMs - rx.stampMs > 500; });
            for (const auto& rx : recentExplosions_) {
                if ((rx.pos - ev.vecA).LengthSq() <= 16.0f && nowMs - rx.stampMs <= 350) {
                    return; // Deduplicate identical explosion reports
                }
            }
            recentExplosions_.push_back({ev.vecA, nowMs});
        }
        // Validate authority for entity-scoped events
        if (ev.netId != INVALID_ENTITY_ID) {
            const NetEntity* ent = repWorld_.Find(ev.netId);
            if (ent && ent->type != NetEntityType::Player && ent->ownerPlayerId != senderId) {
                ++repWorld_.MutableMetrics().rejectedStaleUpdates;
                return;
            }
            if (ent) ev.authorityEpoch = ent->authorityEpoch;
        }
        ++repWorld_.MutableMetrics().eventsSent;
        ByteWriter ew;
        WriteGameEvent(ew, ev);
        for (auto& [oid, op] : players_) {
            if (oid == senderId || !op.replication) continue;
            if (srcIt == players_.end() || (op.state.position - srcPos).LengthSq() <= 290.0f * 290.0f) {
                SendReliableTo(op, PacketType::GameEvent, ew.Data());
            }
        }
        return;
    }

    if (type == PacketType::BaselineAck) {
        ByteReader r(payload, payloadLen);
        uint16_t count = r.ReadU16();
        if (!r.Ok() || count > 128) return;
        std::lock_guard<std::mutex> lock(mutex_);
        for (uint16_t i = 0; i < count; ++i) {
            uint32_t netId = r.ReadU32();
            uint32_t ver = r.ReadU32();
            if (!r.Ok()) break;
            repWorld_.AckClientBaseline(senderId, netId, ver);
        }
        return;
    }

    if (type == PacketType::BaselineReq) {
        ByteReader r(payload, payloadLen);
        uint32_t netId = r.ReadU32();
        if (!r.Ok()) return;
        std::lock_guard<std::mutex> lock(mutex_);
        repWorld_.RequestFullBaseline(senderId, netId);
        return;
    }

    if (type == PacketType::StateBagUpdate) {
        ByteReader r(payload, payloadLen);
        std::string bagName = r.ReadString(64);
        std::string key = r.ReadString(64);
        std::string valJson = r.ReadString(2048);
        if (!r.Ok() || bagName.empty() || key.empty()) return;

        bool allowed = false;
        if (bagName == ("player:" + std::to_string(senderId))) {
            allowed = true;
        } else if (bagName.rfind("entity:", 0) == 0) {
            try {
                uint32_t nid = static_cast<uint32_t>(std::stoul(bagName.substr(7)));
                std::lock_guard<std::mutex> lock(mutex_);
                const NetEntity* ent = repWorld_.Find(nid);
                if (!ent && nid < 0x10000000u) ent = repWorld_.Find(ReplicationWorld::VehicleNetId(nid));
                if (ent && ent->ownerPlayerId == senderId) allowed = true;
            } catch (...) {}
        }
        if (!allowed) {
            std::lock_guard<std::mutex> lock(mutex_);
            ++repWorld_.MutableMetrics().rejectedStaleUpdates;
            return;
        }
        SetStateBag(bagName, key, valJson, true, senderId);
        return;
    }
}

void Server::SendReliableTo(ConnectedPlayer& p, PacketType type, const std::vector<uint8_t>& payload) {
    uint16_t seq = p.peer.NextSendSeq();
    uint8_t flags = PF_RELIABLE;
    if (p.peer.Ordered()) flags |= PF_ORDERED;
    auto pkt = BuildPacket(type, flags, seq, p.peer.LastRemoteSeq(), payload);
    p.peer.TrackOutgoingReliable(seq, pkt, UdpSocket::NowMs());
    socket_.SendTo(p.endpoint, pkt.data(), pkt.size());
}

void Server::QueueState(ConnectedPlayer& p, PacketType type, const std::vector<uint8_t>& data) {
    if (!p.batches || data.size()>255) return SendUnreliableTo(p,type,data);
    if (sizeof(PacketHeader)+p.batch.size()+2+data.size()>MAX_PACKET_SIZE) {
        SendUnreliableTo(p,PacketType::StateBatch,p.batch);
        p.batch.clear();
    }
    p.batch.push_back(uint8_t(type));
    p.batch.push_back(uint8_t(data.size()));
    p.batch.insert(p.batch.end(),data.begin(),data.end());
}

void Server::SendUnreliableTo(ConnectedPlayer& p, PacketType type, const std::vector<uint8_t>& payload) {
    uint16_t seq = p.peer.NextSnapshotSeq();
    auto pkt = BuildPacket(type, PF_SEQUENCED, seq, p.peer.LastRemoteSeq(), payload);
    if (socket_.SendTo(p.endpoint, pkt.data(), pkt.size()) &&
        (type==PacketType::PlayerState || type==PacketType::VehicleState || type==PacketType::StateBatch)) {
        ++windowSnapshots_;
        windowBytes_+=pkt.size();
    }
}

void Server::BroadcastReliable(PacketType type, const std::vector<uint8_t>& payload, uint16_t excludeId) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [id, p] : players_) {
        if (id != excludeId) {
            SendReliableTo(p, type, payload);
        }
    }
}

void Server::PublishOwner(VehicleStateSnapshot& vehicle) {
    carRates_[vehicle.entityId].anchored = false;
    if (vehicle.ownerPlayerId == INVALID_PLAYER_ID) {
        // No simulator remains. Late joiners must see the same parked pose
        // instead of extrapolating the last driver's velocity.
        vehicle.velocity = {};
        vehicle.angularVelocity = {};
        vehicle.throttle = vehicle.brake = 0.f;
    }
    ByteWriter w;
    w.WriteVehicleState(vehicle);
    for (auto& [id, p] : players_)
        if (p.peer.Ordered()) SendReliableTo(p, PacketType::VehicleState, w.Data());
}

void Server::ReleaseSeat(ConnectedPlayer& player) {
    auto id = player.state.vehicleId;
    player.state.vehicleId = INVALID_ENTITY_ID;
    player.state.seatIndex = -1;
    player.state.moveFlags &= ~PMF_IN_VEHICLE;
    auto it = vehicles_.find(id);
    if (it == vehicles_.end()) return;
    auto& vehicle = it->second;
    if (vehicle.driverPlayerId == player.id) vehicle.driverPlayerId = INVALID_PLAYER_ID;
    if (vehicle.ownerPlayerId != player.id) return;
    vehicle.ownerPlayerId = INVALID_PLAYER_ID;
    int bestSeat = 128;
    for (const auto& [otherId, other] : players_) {
        if (other.state.vehicleId == id && other.state.seatIndex >= 0 && other.state.seatIndex < bestSeat) {
            bestSeat = other.state.seatIndex;
            vehicle.ownerPlayerId = otherId;
        }
    }
    PublishOwner(vehicle);
}

void Server::DisconnectPlayer(uint16_t playerId, const std::string& reason) {
    std::string pname;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = players_.find(playerId);
        if (it == players_.end() || it->second.dropping) return;
        it->second.dropping = true;
        if (loginPlayer_ == playerId) loginPlayer_ = INVALID_PLAYER_ID;
        pname = it->second.name;
    }

    // Fire playerDropped BEFORE erasing so GetPlayerName(source) / GetPlayerEP(source) remain valid in Lua handlers
    Logger::Log(LogLevel::Info, "Disconnect", "Player '" + pname + "' (ID=" + std::to_string(playerId) + ") left: " + reason);
    ConnectedPlayer leaving;
    if (!loginRequired_ || (GetPlayerSnapshot(playerId, leaving) && leaving.loginResult))
        resources_.DispatchServerEvent("playerDropped", playerId, nlohmann::json::array({reason}).dump());

    {
        std::lock_guard<std::mutex> lock(mutex_);
        stateBags_.erase("player:" + std::to_string(playerId));
        auto it = players_.find(playerId);
        if (it == players_.end()) return;

        ByteWriter dw;
        dw.WriteString(reason);
        SendReliableTo(it->second, PacketType::Disconnect, dw.Data());

        endpointToId_.erase(it->second.endpoint);
        pedRates_.erase(it->first);
        players_.erase(it);

        auto migrated = repWorld_.HandlePlayerDisconnect(playerId, UdpSocket::NowMs());
        for (uint32_t nid : migrated) {
            const NetEntity* ne = repWorld_.Find(nid);
            if (!ne) continue;
            GameEventMessage ev{};
            ev.eventType = GameEventType::AuthorityChange;
            ev.netId = nid;
            ev.sourcePlayerId = ne->ownerPlayerId;
            ev.authorityEpoch = ne->authorityEpoch;
            ByteWriter ew;
            WriteGameEvent(ew, ev);
            for (auto& [oid, op] : players_) {
                if (op.replication) SendReliableTo(op, PacketType::GameEvent, ew.Data());
            }
        }

        // Release or transfer ownership of any vehicles held by the departing player
        for (auto& [vid, vs] : vehicles_) {
            if (vs.driverPlayerId == playerId) vs.driverPlayerId = INVALID_PLAYER_ID;
            if (vs.ownerPlayerId == playerId) {
                uint16_t newOwner = INVALID_PLAYER_ID;
                int bestSeat = 127;
                for (const auto& [oid, op] : players_) {
                    if (op.state.vehicleId == vid && op.state.seatIndex >= 0 && op.state.seatIndex < bestSeat) {
                        bestSeat = op.state.seatIndex;
                        newOwner = oid;
                    }
                }
                vs.ownerPlayerId = newOwner;
                PublishOwner(vs);
            }
        }

        ByteWriter lw;
        lw.WriteU16(playerId);
        lw.WriteString(reason);
        for (auto& [oid, op] : players_) {
            SendReliableTo(op, PacketType::PlayerLeave, lw.Data());
        }
    }
}

void Server::BroadcastChat(const std::string& sender, const std::string& text, uint16_t targetPlayer) {
    ByteWriter w;
    w.WriteString(sender, 64);
    w.WriteString(text, 256);

    std::lock_guard<std::mutex> lock(mutex_);
    if (targetPlayer != INVALID_PLAYER_ID) {
        auto it = players_.find(targetPlayer);
        if (it != players_.end()) SendReliableTo(it->second, PacketType::ChatMessage, w.Data());
    } else {
        for (auto& [id, p] : players_) SendReliableTo(p, PacketType::ChatMessage, w.Data());
    }
}

void Server::TriggerClientEvent(const std::string& eventName, uint16_t targetPlayer, const std::string& jsonArgs) {
    if (eventName.empty() || eventName.size() > 128 || jsonArgs.size() > 65536) {
        Logger::Log(LogLevel::Warn, "Net", "Oversized Lua event: " + eventName);
        return;
    }

    ByteWriter w;
    if (jsonArgs.size() <= 1300 && w.WriteString(eventName, 128) && w.WriteString(jsonArgs, 1300) &&
        w.Data().size() <= MAX_PACKET_SIZE - sizeof(PacketHeader)) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (targetPlayer != INVALID_PLAYER_ID) {
            auto it = players_.find(targetPlayer);
            if (it != players_.end()) SendReliableTo(it->second, PacketType::NetEvent, w.Data());
        } else {
            for (auto& [id, p] : players_) SendReliableTo(p, PacketType::NetEvent, w.Data());
        }
        return;
    }

    static std::atomic<uint32_t> s_nextChunkMsgId{1};
    uint32_t msgId = s_nextChunkMsgId.fetch_add(1);
    constexpr size_t kChunkSize = 1000;
    uint16_t totalChunks = static_cast<uint16_t>((jsonArgs.size() + kChunkSize - 1) / kChunkSize);
    if (totalChunks == 0) totalChunks = 1;

    std::lock_guard<std::mutex> lock(mutex_);
    for (uint16_t ci = 0; ci < totalChunks; ++ci) {
        size_t offset = static_cast<size_t>(ci) * kChunkSize;
        size_t len = std::min(kChunkSize, jsonArgs.size() - offset);
        ByteWriter cw;
        cw.WriteU32(msgId);
        cw.WriteU16(ci);
        cw.WriteU16(totalChunks);
        cw.WriteString(eventName, 128);
        cw.WriteString(jsonArgs.substr(offset, len), 1100);
        if (targetPlayer != INVALID_PLAYER_ID) {
            auto it = players_.find(targetPlayer);
            if (it != players_.end()) SendReliableTo(it->second, PacketType::NetEventChunk, cw.Data());
        } else {
            for (auto& [id, p] : players_) SendReliableTo(p, PacketType::NetEventChunk, cw.Data());
        }
    }
}

uint32_t Server::CreateServerVehicle(uint32_t modelHash, const Vec3& pos, float heading) {
    VehicleStateSnapshot vs;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        vs.entityId = nextEntityId_++;
        vs.modelHash = modelHash;
        vs.position = pos;
        vs.rotation = {0.0f, 0.0f, heading};
        float halfYaw = heading * (3.14159265f / 360.0f);
        vs.quaternion = {0.0f, 0.0f, std::sin(halfYaw), std::cos(halfYaw)};
        vs.health = 1000.0f;
        vs.engineHealth = 1000.0f;
        vs.timestampMs = static_cast<uint32_t>(UdpSocket::NowMs());
        vehicles_[vs.entityId] = vs;
        repWorld_.UpsertVehicle(vs.entityId, vs, UdpSocket::NowMs());

        ByteWriter w;
        w.WriteVehicleState(vs);
        for (auto& [id, p] : players_) {
            SendReliableTo(p, PacketType::VehicleCreate, w.Data());
        }
    }
    Logger::Log(LogLevel::Info, "Entity", "Created vehicle ID=" + std::to_string(vs.entityId) + " model=0x" + HexU32(modelHash));
    return vs.entityId;
}

bool Server::SetPlayerPosition(uint16_t playerId, const Vec3& pos) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = players_.find(playerId);
    if (it == players_.end()) return false;
    it->second.state.position = pos;
    ByteWriter w;
    w.WritePlayerState(it->second.state);
    SendReliableTo(it->second, PacketType::PlayerSpawn, w.Data());
    return true;
}

bool Server::SetPlayerHealth(uint16_t playerId, float health) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = players_.find(playerId);
    if (it == players_.end()) return false;
    it->second.state.health = health;
    ByteWriter w;
    w.WritePlayerState(it->second.state);
    SendReliableTo(it->second, PacketType::PlayerSpawn, w.Data());
    return true;
}

void Server::WriteWorldState(ByteWriter& w, uint64_t now) const {
    uint64_t elapsed = now >= worldClockMs_ ? now-worldClockMs_ : 0;
    int minutes = (cfg_.defaultHour*60 + cfg_.defaultMinute +
        (cfg_.clockMillisPerMinute > 0 ? (elapsed / cfg_.clockMillisPerMinute)%1440 : 0)) % 1440;
    w.WriteI32(minutes/60);
    w.WriteI32(minutes%60);
    w.WriteI32(cfg_.defaultWeather);
}

void Server::SetWorldState(int hour, int minute, int weather) {
    auto now = UdpSocket::NowMs();
    if (hour >= 0 || minute >= 0) {
        uint64_t elapsed = now >= worldClockMs_ ? now-worldClockMs_ : 0;
        int current = (cfg_.defaultHour*60 + cfg_.defaultMinute +
            (cfg_.clockMillisPerMinute > 0 ? (elapsed / cfg_.clockMillisPerMinute)%1440 : 0)) % 1440;
        cfg_.defaultHour = current/60;
        cfg_.defaultMinute = current%60;
        worldClockMs_ = now;
    }
    if (hour >= 0) cfg_.defaultHour = std::clamp(hour, 0, 23);
    if (minute >= 0) cfg_.defaultMinute = std::clamp(minute, 0, 59);
    if (weather >= 0) cfg_.defaultWeather = std::clamp(weather, 0, 9);

    ByteWriter w;
    WriteWorldState(w, now);
    BroadcastReliable(PacketType::WorldSync, w.Data());
}

bool Server::KickPlayer(uint16_t playerId, const std::string& reason) {
    DisconnectPlayer(playerId, "Kicked: " + reason);
    return true;
}

bool Server::BanPlayer(uint16_t playerId, const std::string& reason) {
    std::string ip;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = players_.find(playerId);
        if (it == players_.end()) return false;
        ip = it->second.ipString;
        bannedIps_.insert(ip);
        SaveBans();
    }
    DisconnectPlayer(playerId, "Banned: " + reason);
    return true;
}

bool Server::UnbanIp(const std::string& ip) {
    std::lock_guard<std::mutex> lock(mutex_);
    bool removed = bannedIps_.erase(ip) > 0;
    if (removed) SaveBans();
    return removed;
}

std::vector<ConnectedPlayer> Server::GetPlayersSnapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ConnectedPlayer> out;
    out.reserve(players_.size());
    for (const auto& [id, p] : players_) out.push_back(p);
    return out;
}

// Script lookups must not copy the reliable packet queue or snapshot batch.
bool Server::GetScriptPlayer(uint16_t id, ScriptPlayer& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = players_.find(id);
    if (it == players_.end()) return false;
    auto& p = it->second;
    out = {p.id, p.endpoint, p.name, p.ipString, p.state.position, uint32_t(p.peer.GetRttMs()), p.dropping};
    return true;
}

std::vector<uint16_t> Server::GetPlayerIds() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<uint16_t> result;
    result.reserve(players_.size());
    for (const auto& [id,p] : players_) result.push_back(id);
    return result;
}

bool Server::GetPlayerSnapshot(uint16_t id, ConnectedPlayer& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = players_.find(id);
    if (it == players_.end()) return false;
    out = it->second;
    return true;
}

std::unordered_map<uint32_t, VehicleStateSnapshot> Server::GetVehiclesSnapshot() {
    std::lock_guard<std::mutex> lock(mutex_);
    return vehicles_;
}

std::string Server::BuildInfoJson() {
    auto players = GetPlayersSnapshot();
    nlohmann::json j;
    j["hostname"] = cfg_.hostname;
    j["gamemode"] = cfg_.gamemode;
    j["tags"] = cfg_.tags;
    j["clients"] = players.size();
    j["maxclients"] = cfg_.maxClients;
    j["password"] = !cfg_.password.empty();
    j["protocol"] = PROTOCOL_VERSION;
    j["game"] = "gta4";
    return j.dump();
}

std::string Server::BuildPlayersJson() {
    auto players = GetPlayersSnapshot();
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& p : players) {
        arr.push_back({{"id", p.id}, {"name", p.name}, {"ping", p.peer.GetRttMs()}});
    }
    return arr.dump();
}

void Server::HandleConsoleCommand(const std::string& line) {
    std::istringstream iss(line);
    std::string cmd;
    iss >> cmd;
    if (cmd.empty()) return;

    if (cmd == "help") {
        Logger::Log(LogLevel::Info, "Console", "Commands: help, status, players, say <msg>, kick <id> [reason], ban <id> [reason], unban <ip>, ensure <res>, restart <res>, stop <res>, quit");
    } else if (cmd == "status") {
        auto players = GetPlayersSnapshot();
        auto resList = resources_.ListResources();
        Logger::Log(LogLevel::Info, "Status", "Hostname: " + cfg_.hostname + " | Players: " + std::to_string(players.size()) + "/" + std::to_string(cfg_.maxClients) + " | Vehicles: " + std::to_string(GetVehiclesSnapshot().size()) + " | Resources: " + std::to_string(resList.size()));
    } else if (cmd == "players") {
        auto players = GetPlayersSnapshot();
        if (players.empty()) {
            Logger::Log(LogLevel::Info, "Players", "No players connected.");
        } else {
            for (const auto& p : players) {
                Logger::Log(LogLevel::Info, "Players", "ID=" + std::to_string(p.id) + " Name='" + p.name + "' IP=" + p.ipString + " Ping=" + std::to_string(p.peer.GetRttMs()) + "ms");
            }
        }
    } else if (cmd == "say") {
        std::string msg;
        std::getline(iss, msg);
        if (!msg.empty() && msg[0] == ' ') msg.erase(0, 1);
        if (!msg.empty()) {
            BroadcastChat("Server", msg);
            Logger::Log(LogLevel::Info, "Say", msg);
        }
    } else if (cmd == "kick") {
        int id = 0;
        iss >> id;
        std::string reason;
        std::getline(iss, reason);
        if (reason.empty()) reason = "Kicked by console";
        KickPlayer(static_cast<uint16_t>(id), reason);
    } else if (cmd == "ban") {
        int id = 0;
        iss >> id;
        std::string reason;
        std::getline(iss, reason);
        if (reason.empty()) reason = "Banned by console";
        BanPlayer(static_cast<uint16_t>(id), reason);
    } else if (cmd == "unban") {
        std::string ip;
        iss >> ip;
        if (UnbanIp(ip)) Logger::Log(LogLevel::Info, "Ban", "Unbanned IP " + ip);
        else Logger::Log(LogLevel::Warn, "Ban", "IP not found in ban list: " + ip);
    } else if (cmd == "ensure") {
        std::string res;
        iss >> res;
        resources_.EnsureResource(cfg_.resourcesDir, res);
    } else if (cmd == "restart") {
        std::string res;
        iss >> res;
        resources_.RestartResource(cfg_.resourcesDir, res);
    } else if (cmd == "stop") {
        std::string res;
        iss >> res;
        resources_.StopResource(res);
    } else if (cmd == "quit" || cmd == "exit") {
        Stop();
    } else {
        std::vector<std::string> args;
        std::string a;
        while (iss >> a) args.push_back(a);
        if (!resources_.ExecuteCommand(INVALID_PLAYER_ID, cmd, args)) {
            Logger::Log(LogLevel::Warn, "Console", "Unknown command '" + cmd + "'. Type 'help'.");
        }
    }
}

void Server::SetPlayerRoutingBucket(uint16_t playerId, uint32_t bucket) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = players_.find(playerId);
        if (it == players_.end()) return;
        it->second.routingBucket = bucket;
        repWorld_.SetEntityRoutingBucket(ReplicationWorld::PlayerNetId(playerId), bucket);
        ByteWriter bw;
        bw.WriteU32(bucket);
        SendReliableTo(it->second, PacketType::RoutingBucket, bw.Data());
    }
    Logger::Log(LogLevel::Info, "Bucket", "Player ID=" + std::to_string(playerId) + " routingBucket=" + std::to_string(bucket));
}

uint32_t Server::GetPlayerRoutingBucket(uint16_t playerId) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(mutex_));
    auto it = players_.find(playerId);
    return (it != players_.end()) ? it->second.routingBucket : 0;
}

void Server::SetEntityRoutingBucket(uint32_t netOrEntityId, uint32_t bucket) {
    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t resolved = netOrEntityId;
    if (!repWorld_.Find(resolved)) {
        if (repWorld_.Find(ReplicationWorld::VehicleNetId(netOrEntityId))) {
            resolved = ReplicationWorld::VehicleNetId(netOrEntityId);
        } else if (repWorld_.Find(ReplicationWorld::PedNetId(netOrEntityId))) {
            resolved = ReplicationWorld::PedNetId(netOrEntityId);
        } else if (repWorld_.Find(ReplicationWorld::ObjectNetId(netOrEntityId))) {
            resolved = ReplicationWorld::ObjectNetId(netOrEntityId);
        } else if (repWorld_.Find(ReplicationWorld::PlayerNetId(static_cast<uint16_t>(netOrEntityId)))) {
            resolved = ReplicationWorld::PlayerNetId(static_cast<uint16_t>(netOrEntityId));
        }
    }
    repWorld_.SetEntityRoutingBucket(resolved, bucket);
}

uint32_t Server::GetEntityRoutingBucket(uint32_t netOrEntityId) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(mutex_));
    if (repWorld_.Find(netOrEntityId)) return repWorld_.GetEntityRoutingBucket(netOrEntityId);
    if (repWorld_.Find(ReplicationWorld::VehicleNetId(netOrEntityId))) {
        return repWorld_.GetEntityRoutingBucket(ReplicationWorld::VehicleNetId(netOrEntityId));
    }
    if (repWorld_.Find(ReplicationWorld::PedNetId(netOrEntityId))) {
        return repWorld_.GetEntityRoutingBucket(ReplicationWorld::PedNetId(netOrEntityId));
    }
    return 0;
}

void Server::SetStateBag(const std::string& bagName, const std::string& key, const std::string& valJson,
                         bool replicated, uint16_t /*sourcePlayer*/) {
    if (bagName.empty() || key.empty()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (valJson.empty() || valJson == "null") {
            auto bit = stateBags_.find(bagName);
            if (bit != stateBags_.end()) {
                bit->second.erase(key);
                if (bit->second.empty()) stateBags_.erase(bit);
            }
        } else {
            stateBags_[bagName][key] = valJson;
        }
        if (replicated) {
            ByteWriter sb;
            sb.WriteString(bagName, 64);
            sb.WriteString(key, 64);
            sb.WriteString(valJson.empty() ? "null" : valJson, 2048);
            sb.WriteU8(1);

            bool isEntityBag = (bagName.rfind("entity:", 0) == 0);
            bool isPlayerBag = (bagName.rfind("player:", 0) == 0);
            uint32_t entityNid = INVALID_ENTITY_ID;
            uint16_t bagPlayerId = INVALID_PLAYER_ID;
            if (isEntityBag) {
                try { entityNid = static_cast<uint32_t>(std::stoul(bagName.substr(7))); } catch (...) {}
            } else if (isPlayerBag) {
                try { bagPlayerId = static_cast<uint16_t>(std::stoul(bagName.substr(7))); } catch (...) {}
            }

            uint32_t pBucket = 0;
            if (isPlayerBag) {
                auto pit = players_.find(bagPlayerId);
                if (pit != players_.end()) pBucket = pit->second.routingBucket;
            }

            for (auto& [pid, p] : players_) {
                if (isEntityBag && entityNid != INVALID_ENTITY_ID) {
                    if (p.replication && !repWorld_.IsEntityRelevantToClient(pid, entityNid)) continue;
                    if (!p.replication && repWorld_.Find(entityNid) &&
                        repWorld_.GetEntityRoutingBucket(entityNid) != p.routingBucket) continue;
                } else if (isPlayerBag && bagPlayerId != INVALID_PLAYER_ID) {
                    if (pid != bagPlayerId && p.routingBucket != pBucket) continue;
                }
                SendReliableTo(p, PacketType::StateBagUpdate, sb.Data());
            }
        }
    }
    resources_.DispatchStateBagChange(bagName, key, valJson.empty() ? "null" : valJson, replicated);
}

std::string Server::GetStateBag(const std::string& bagName, const std::string& key) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(mutex_));
    auto bit = stateBags_.find(bagName);
    if (bit == stateBags_.end()) return {};
    auto kit = bit->second.find(key);
    return (kit != bit->second.end()) ? kit->second : std::string{};
}

bool Server::IsPlayerReplication(uint16_t playerId) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(mutex_));
    auto it = players_.find(playerId);
    return (it != players_.end()) && it->second.replication;
}

void Server::SyncWorldPedState(uint32_t pedId, uint16_t ownerId, uint32_t modelHash, const Vec3& pos, float heading,
                               const Vec3& vel, float speed, uint16_t moveFlags, uint32_t aiTaskId, bool ragdoll, float health, bool dead) {
    uint64_t nowMs = UdpSocket::NowMs();
    PedStateSnapshot ps{};
    ps.entityId = pedId;
    ps.modelHash = modelHash;
    ps.ownerPlayerId = ownerId ? ownerId : INVALID_PLAYER_ID;
    ps.timestampMs = static_cast<uint32_t>(nowMs & 0xFFFFFFFFu);
    ps.position = pos;
    ps.heading = heading;
    ps.velocity = vel;
    ps.speed = speed;
    ps.moveFlags = moveFlags;
    ps.aiTaskId = aiTaskId;
    ps.ragdoll = ragdoll;
    ps.health = health;
    ps.dead = dead;
    std::lock_guard<std::mutex> lock(mutex_);
    repWorld_.UpsertPed(pedId, ps, nowMs);
}

void Server::SyncWorldTrafficState(uint32_t worldId, uint16_t ownerId, uint32_t modelHash, const Vec3& pos, float heading,
                                   float pitch, float roll, const Vec3& vel, float health, uint16_t flags, uint16_t epoch) {
    uint64_t nowMs = UdpSocket::NowMs();
    uint32_t mappedId = 0x08000000u | (worldId & 0x07FFFFFFu);
    VehicleStateSnapshot vs{};
    vs.entityId = mappedId;
    vs.modelHash = modelHash;
    vs.ownerPlayerId = ownerId ? ownerId : INVALID_PLAYER_ID;
    vs.timestampMs = static_cast<uint32_t>(nowMs & 0xFFFFFFFFu);
    vs.position = pos;
    vs.rotation = {pitch, roll, heading};
    vs.velocity = vel;
    vs.health = health;
    vs.engineHealth = health;
    vs.flags = flags;
    vs.extrasMask = epoch;
    std::lock_guard<std::mutex> lock(mutex_);
    repWorld_.UpsertVehicle(mappedId, vs, nowMs);
}

void Server::RemoveWorldEntity(const std::string& kind, uint32_t worldId) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (kind == "traffic") {
        repWorld_.RemoveEntity(ReplicationWorld::VehicleNetId(0x08000000u | (worldId & 0x07FFFFFFu)));
    } else if (kind == "ped") {
        repWorld_.RemoveEntity(ReplicationWorld::PedNetId(worldId));
    }
}

void Server::BroadcastResourceControl(uint8_t op, const std::string& resName) {
    if (!running_.load() || resName.empty()) return;
    std::string manifest = (op == 1) ? resources_.BuildSingleResourceJson(resName) : "{}";
    ByteWriter w;
    w.WriteU8(op);
    w.WriteString(resName, 64);
    w.WriteU16(cfg_.port);
    w.WriteString(manifest, 1100);
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [pid, p] : players_) {
        SendReliableTo(p, PacketType::ResourceCtrl, w.Data());
    }
}

void Server::RecordPlayerSample(ConnectedPlayer& p, uint64_t nowMs) {
    auto& slot = p.hitHistory[p.hitHistoryHead];
    slot.serverMs = nowMs;
    slot.position = p.state.position;
    slot.velocity = p.state.velocity;
    slot.moveFlags = p.state.moveFlags;
    p.hitHistoryHead = (p.hitHistoryHead + 1) % ConnectedPlayer::HIT_HISTORY_SIZE;
    if (p.hitHistoryCount < ConnectedPlayer::HIT_HISTORY_SIZE) {
        ++p.hitHistoryCount;
    }
}

bool Server::SamplePlayerAtTime(const ConnectedPlayer& p, uint64_t targetMs, Vec3& outPos) {
    if (p.hitHistoryCount == 0) return false;
    const size_t n = p.hitHistoryCount;
    const size_t oldestIdx = (p.hitHistoryHead + ConnectedPlayer::HIT_HISTORY_SIZE - n) % ConnectedPlayer::HIT_HISTORY_SIZE;
    const auto& oldest = p.hitHistory[oldestIdx];
    const auto& newest = p.hitHistory[(p.hitHistoryHead + ConnectedPlayer::HIT_HISTORY_SIZE - 1) % ConnectedPlayer::HIT_HISTORY_SIZE];
    if (targetMs <= oldest.serverMs) {
        outPos = oldest.position;
        return true;
    }
    if (targetMs >= newest.serverMs) {
        outPos = newest.position;
        return true;
    }
    for (size_t i = 0; i + 1 < n; ++i) {
        const auto& a = p.hitHistory[(oldestIdx + i) % ConnectedPlayer::HIT_HISTORY_SIZE];
        const auto& b = p.hitHistory[(oldestIdx + i + 1) % ConnectedPlayer::HIT_HISTORY_SIZE];
        if (targetMs >= a.serverMs && targetMs <= b.serverMs) {
            uint64_t span = b.serverMs - a.serverMs;
            float t = (span > 0) ? static_cast<float>(targetMs - a.serverMs) / static_cast<float>(span) : 0.0f;
            outPos = Lerp(a.position, b.position, std::clamp(t, 0.0f, 1.0f));
            return true;
        }
    }
    outPos = newest.position;
    return true;
}

float Server::DistancePointToSegmentSq(const Vec3& pt, const Vec3& a, const Vec3& b) {
    Vec3 ab{b.x - a.x, b.y - a.y, b.z - a.z};
    float lenSq = ab.LengthSq();
    if (lenSq <= 1e-6f) return (pt - a).LengthSq();
    float t = ((pt.x - a.x) * ab.x + (pt.y - a.y) * ab.y + (pt.z - a.z) * ab.z) / lenSq;
    t = std::clamp(t, 0.0f, 1.0f);
    Vec3 closest{a.x + ab.x * t, a.y + ab.y * t, a.z + ab.z * t};
    return (pt - closest).LengthSq();
}

bool Server::SamplePlayerHistoryPos(uint16_t playerId, uint64_t targetMs, Vec3& outPos) const {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(mutex_));
    auto it = players_.find(playerId);
    if (it == players_.end()) return false;
    return SamplePlayerAtTime(it->second, targetMs, outPos);
}

} // namespace fourm::server
