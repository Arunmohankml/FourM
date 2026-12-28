#include "fourm_server/http_discovery.hpp"
#include "fourm_server/logger.hpp"

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <sstream>
#include "fourm/udp_socket.hpp"

namespace fourm::server {

HttpDiscoveryServer::~HttpDiscoveryServer() {
    Stop();
}

bool HttpDiscoveryServer::Start(uint16_t port, JsonProvider infoProvider, JsonProvider playersProvider,
                                  JsonProvider resourcesProvider, FileProvider fileProvider, const std::string& bindIp) {
    Stop();
    infoProvider_ = std::move(infoProvider);
    playersProvider_ = std::move(playersProvider);
    resourcesProvider_ = std::move(resourcesProvider);
    fileProvider_ = std::move(fileProvider);

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        return false;
    }

    int opt = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    u_long nonBlock = 1;
    if (ioctlsocket(s, FIONBIO, &nonBlock) != 0) { closesocket(s); return false; }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    if (inet_pton(AF_INET, bindIp.c_str(), &addr.sin_addr) != 1) { closesocket(s); return false; }
    addr.sin_port = htons(port);

    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR || listen(s, 16) == SOCKET_ERROR) {
        closesocket(s);
        return false;
    }

    listenSock_ = static_cast<uintptr_t>(s);
    Logger::Log(LogLevel::Info, "HTTP", "Discovery & resource streaming listening on TCP port " + std::to_string(port));
    return true;
}

void HttpDiscoveryServer::Poll() {
    if (listenSock_ == static_cast<uintptr_t>(-1)) return;

    auto now = UdpSocket::NowMs();
    for (int i = 0; i < 16 && requests_.size() < 32; ++i) {
        sockaddr_in cliAddr{};
        int cliLen = sizeof(cliAddr);
        SOCKET c = accept(static_cast<SOCKET>(listenSock_), reinterpret_cast<sockaddr*>(&cliAddr), &cliLen);
        if (c == INVALID_SOCKET) break;

        requests_.push_back({c, now + 3000});
    }

    // Accepted sockets inherit nonblocking mode. Preserve incomplete requests
    // and short writes across ticks instead of closing on WSAEWOULDBLOCK.
    std::erase_if(requests_, [&](Request& request) {
        SOCKET c = request.socket;
        auto close = [&] { closesocket(c); return true; };
        if (now >= request.deadline) return close();
        if (request.output.empty()) {
            char buf[4096];
            int r = recv(c, buf, sizeof(buf), 0);
            if (r == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) return false;
            if (r <= 0) return close();
            request.input.append(buf, r);
            if (request.input.size() > sizeof(buf)) return close();
            if (request.input.find("\r\n\r\n") == std::string::npos) return false;
            std::istringstream iss(request.input);
            std::string method, path;
            iss >> method >> path;

            std::string body;
            std::string status = "200 OK";
            std::string contentType = "application/json; charset=utf-8";

            if (path == "/info.json" || path == "/") {
                body = infoProvider_ ? infoProvider_() : "{}";
            } else if (path == "/players.json") {
                body = playersProvider_ ? playersProvider_() : "[]";
            } else if (path == "/resources.json") {
                body = resourcesProvider_ ? resourcesProvider_() : "[]";
            } else if (path.rfind("/files/", 0) == 0 && fileProvider_) {
                std::string rest = path.substr(7);
                auto slash = rest.find('/');
                if (slash != std::string::npos) {
                    std::string resName = rest.substr(0, slash);
                    std::string relPath = rest.substr(slash + 1);
                    if (fileProvider_(resName, relPath, body)) {
                        contentType = "application/octet-stream";
                    } else {
                        status = "404 Not Found";
                        body = "{\"error\":\"file_not_found\"}";
                    }
                } else {
                    status = "400 Bad Request";
                    body = "{\"error\":\"bad_file_path\"}";
                }
            } else {
                status = "404 Not Found";
                body = "{\"error\":\"not_found\"}";
            }

            std::ostringstream resp;
            resp << "HTTP/1.1 " << status << "\r\n"
                 << "Content-Type: " << contentType << "\r\n"
                 << "Access-Control-Allow-Origin: *\r\n"
                 << "Content-Length: " << body.size() << "\r\n"
                 << "Connection: close\r\n\r\n";

            request.output = resp.str() + body;
        }
        auto remaining = request.output.size() - request.sent;
        int n = send(c, request.output.data() + request.sent,
                     static_cast<int>(std::min<size_t>(remaining, 262144)), 0);
        if (n == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) return false;
        if (n <= 0) return close();
        request.sent += n;
        request.deadline = now + 3000;
        if (request.sent == request.output.size()) return close();
        return false;
    });
}

void HttpDiscoveryServer::Stop() {
    for (const auto& request : requests_) closesocket(request.socket);
    requests_.clear();
    if (listenSock_ != static_cast<uintptr_t>(-1)) {
        closesocket(static_cast<SOCKET>(listenSock_));
        listenSock_ = static_cast<uintptr_t>(-1);
    }
}

} // namespace fourm::server
