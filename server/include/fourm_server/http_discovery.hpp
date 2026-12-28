#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fourm::server {

class HttpDiscoveryServer {
public:
    using JsonProvider = std::function<std::string()>;
    using FileProvider = std::function<bool(const std::string& resource, const std::string& relPath, std::string& outBytes)>;

    ~HttpDiscoveryServer();
    bool Start(uint16_t port, JsonProvider infoProvider, JsonProvider playersProvider,
               JsonProvider resourcesProvider = nullptr, FileProvider fileProvider = nullptr, const std::string& bindIp = "0.0.0.0");
    void Poll();
    void Stop();

private:
    struct Request {
        uintptr_t socket;
        uint64_t deadline;
        std::string input, output;
        size_t sent = 0;
    };
    std::vector<Request> requests_;
    uintptr_t listenSock_ = static_cast<uintptr_t>(-1);
    JsonProvider infoProvider_;
    JsonProvider playersProvider_;
    JsonProvider resourcesProvider_;
    FileProvider fileProvider_;
};

} // namespace fourm::server
