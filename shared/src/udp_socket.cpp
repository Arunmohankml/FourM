#include "fourm/udp_socket.hpp"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <chrono>
#include <cstdio>

namespace fourm {

bool UdpSocket::InitPlatform() {
    WSADATA wsa{};
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
}

void UdpSocket::ShutdownPlatform() {
    WSACleanup();
}

uint64_t UdpSocket::NowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

std::string Endpoint::ToString() const {
    char ipStr[INET_ADDRSTRLEN] = {};
    in_addr addr{};
    addr.s_addr = ipv4NetworkOrder;
    inet_ntop(AF_INET, &addr, ipStr, sizeof(ipStr));
    char out[64];
    std::snprintf(out, sizeof(out), "%s:%u", ipStr, ntohs(portNetworkOrder));
    return std::string(out);
}

bool Endpoint::FromHostPort(const std::string& host, uint16_t port, Endpoint& out) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) {
        return false;
    }
    auto* sin = reinterpret_cast<sockaddr_in*>(res->ai_addr);
    out.ipv4NetworkOrder = sin->sin_addr.s_addr;
    out.portNetworkOrder = htons(port);
    freeaddrinfo(res);
    return true;
}

UdpSocket::~UdpSocket() {
    Close();
}

bool UdpSocket::Open(uint16_t bindPort, bool nonBlocking, const std::string& bindIp) {
    Close();
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        return false;
    }

    if (nonBlocking) {
        u_long mode = 1;
        if (ioctlsocket(s, FIONBIO, &mode) != 0) { closesocket(s); return false; }
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    if (inet_pton(AF_INET, bindIp.c_str(), &addr.sin_addr) != 1) { closesocket(s); return false; }
    addr.sin_port = htons(bindPort);

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        closesocket(s);
        return false;
    }

    sock_ = static_cast<uintptr_t>(s);
    return true;
}

void UdpSocket::Close() {
    if (sock_ != static_cast<uintptr_t>(-1)) {
        closesocket(static_cast<SOCKET>(sock_));
        sock_ = static_cast<uintptr_t>(-1);
    }
}

bool UdpSocket::IsOpen() const {
    return sock_ != static_cast<uintptr_t>(-1);
}

bool UdpSocket::SendTo(const Endpoint& dst, const uint8_t* data, size_t len) {
    if (!IsOpen()) return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = dst.ipv4NetworkOrder;
    addr.sin_port = dst.portNetworkOrder;
    int sent = sendto(static_cast<SOCKET>(sock_), reinterpret_cast<const char*>(data), static_cast<int>(len), 0,
                      reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    return sent == static_cast<int>(len);
}

int UdpSocket::RecvFrom(Endpoint& src, uint8_t* buf, size_t bufLen) {
    if (!IsOpen()) return -1;
    sockaddr_in addr{};
    int addrLen = sizeof(addr);
    int r = recvfrom(static_cast<SOCKET>(sock_), reinterpret_cast<char*>(buf), static_cast<int>(bufLen), 0,
                     reinterpret_cast<sockaddr*>(&addr), &addrLen);
    if (r < 0) {
        int err = WSAGetLastError();
        if (err == WSAEWOULDBLOCK || err == WSAECONNRESET) return 0;
        return -1;
    }
    src.ipv4NetworkOrder = addr.sin_addr.s_addr;
    src.portNetworkOrder = addr.sin_port;
    return r;
}

} // namespace fourm
