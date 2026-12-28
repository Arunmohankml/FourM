#include "fourm/protocol.hpp"
#include "fourm/serializer.hpp"
#include "fourm/udp_socket.hpp"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

using namespace fourm;

int main(int argc, char** argv) {
    std::string host = (argc >= 2) ? argv[1] : "127.0.0.1";
    uint16_t port = (argc >= 3) ? static_cast<uint16_t>(std::stoi(argv[2])) : DEFAULT_PORT;

    if (!UdpSocket::InitPlatform()) return 1;

    Endpoint ep{};
    if (!Endpoint::FromHostPort(host, port, ep)) {
        std::cerr << "Failed to resolve " << host << "\n";
        return 1;
    }

    UdpSocket c1, c2;
    if (!c1.Open(0, true) || !c2.Open(0, true)) {
        std::cerr << "Failed to open UDP sockets\n";
        return 1;
    }

    auto handshake = [&](UdpSocket& s, const std::string& name) {
        ByteWriter w;
        w.WriteString(name, 64);
        w.WriteString("", 64);
        w.WriteString("1.0.8.0", 32);
        auto pkt = BuildPacket(PacketType::HandshakeReq, PF_RELIABLE, 1, 0, w.Data());
        s.SendTo(ep, pkt.data(), pkt.size());
    };

    handshake(c1, "PlayerOne");
    handshake(c2, "PlayerTwo");

    uint16_t id1 = INVALID_PLAYER_ID, id2 = INVALID_PLAYER_ID;
    uint16_t seq1 = 2, seq2 = 2;
    ReliablePeer peer1, peer2;
    bool c2SawJoin = false, c2SawSync = false, c1SawChat = false, c2SawDisconnect = false;

    uint8_t buf[MAX_PACKET_SIZE];
    Endpoint src{};

    for (int tick = 0; tick < 100; ++tick) {
        for (int k = 0; k < 16; ++k) {
            int n1 = c1.RecvFrom(src, buf, sizeof(buf));
            if (n1 > static_cast<int>(sizeof(PacketHeader))) {
                PacketHeader h{};
                std::memcpy(&h, buf, sizeof(h));
                if (h.flags & PF_RELIABLE) {
                    bool isNew = peer1.AcceptIncomingReliable(h.seq);
                    auto ack = BuildPacket(PacketType::Ack, PF_NONE, 0, peer1.LastRemoteSeq(), {});
                    c1.SendTo(ep, ack.data(), ack.size());
                    if (!isNew) continue;
                }
                ByteReader r(buf + sizeof(h), h.payloadSize);
                if (h.type == static_cast<uint8_t>(PacketType::HandshakeAck) && r.ReadU8() == 1) {
                    id1 = r.ReadU16();
                    std::cout << "[C1] Connected ID=" << id1 << " Server=" << r.ReadString() << "\n";
                } else if (h.type == static_cast<uint8_t>(PacketType::ChatMessage)) {
                    std::string sender = r.ReadString(64);
                    std::string msg = r.ReadString(256);
                    std::cout << "[C1] Chat " << sender << ": " << msg << "\n";
                    c1SawChat = true;
                }
            }
            int n2 = c2.RecvFrom(src, buf, sizeof(buf));
            if (n2 > static_cast<int>(sizeof(PacketHeader))) {
                PacketHeader h{};
                std::memcpy(&h, buf, sizeof(h));
                if (h.flags & PF_RELIABLE) {
                    bool isNew = peer2.AcceptIncomingReliable(h.seq);
                    auto ack = BuildPacket(PacketType::Ack, PF_NONE, 0, peer2.LastRemoteSeq(), {});
                    c2.SendTo(ep, ack.data(), ack.size());
                    if (!isNew) continue;
                }
                ByteReader r(buf + sizeof(h), h.payloadSize);
                if (h.type == static_cast<uint8_t>(PacketType::HandshakeAck) && r.ReadU8() == 1) {
                    id2 = r.ReadU16();
                    std::cout << "[C2] Connected ID=" << id2 << " Server=" << r.ReadString() << "\n";
                } else if (h.type == static_cast<uint8_t>(PacketType::PlayerJoin)) {
                    uint16_t jid = r.ReadU16();
                    std::string jname = r.ReadString();
                    std::cout << "[C2] Saw PlayerJoin ID=" << jid << " Name=" << jname << "\n";
                    if (jid == id1) c2SawJoin = true;
                } else if (h.type == static_cast<uint8_t>(PacketType::PlayerState)) {
                    auto st = r.ReadPlayerState();
                    if (st.playerId == id1 && st.position.x > 10.0f) c2SawSync = true;
                } else if (h.type == static_cast<uint8_t>(PacketType::PlayerLeave)) {
                    uint16_t lid = r.ReadU16();
                    if (lid == id1) c2SawDisconnect = true;
                }
            }
        }

        if (id1 != INVALID_PLAYER_ID && tick == 10) {
            ByteWriter w;
            PlayerStateSnapshot ps;
            ps.playerId = id1;
            ps.timestampMs = 1000;
            ps.position = {55.0f, -12.0f, 14.5f};
            ps.moveFlags = PMF_RUNNING | PMF_JUMPING;
            w.WritePlayerState(ps);
            auto pkt = BuildPacket(PacketType::PlayerState, PF_SEQUENCED, seq1++, 1, w.Data());
            c1.SendTo(ep, pkt.data(), pkt.size());

            ByteWriter cw;
            cw.WriteString("/car");
            auto cpkt = BuildPacket(PacketType::ChatMessage, PF_RELIABLE, seq1++, 1, cw.Data());
            c1.SendTo(ep, cpkt.data(), cpkt.size());
        }
        if (id2 != INVALID_PLAYER_ID && tick == 15) {
            ByteWriter cw;
            cw.WriteString("Hello from PlayerTwo!");
            auto cpkt = BuildPacket(PacketType::ChatMessage, PF_RELIABLE, seq2++, 1, cw.Data());
            c2.SendTo(ep, cpkt.data(), cpkt.size());
        }
        if (id1 != INVALID_PLAYER_ID && tick == 45) {
            auto dpkt = BuildPacket(PacketType::Disconnect, PF_RELIABLE, seq1++, 1, {});
            c1.SendTo(ep, dpkt.data(), dpkt.size());
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    c1.Close();
    c2.Close();
    UdpSocket::ShutdownPlatform();

    std::cout << "Summary: id1=" << id1 << " id2=" << id2
              << " c2SawJoin=" << c2SawJoin
              << " c2SawSync=" << c2SawSync
              << " c1SawChat=" << c1SawChat
              << " c2SawDisconnect=" << c2SawDisconnect << "\n";

    return (id1 != INVALID_PLAYER_ID && id2 != INVALID_PLAYER_ID && c2SawJoin && c2SawSync && c1SawChat && c2SawDisconnect) ? 0 : 2;
}
