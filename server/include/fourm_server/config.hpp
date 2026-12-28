#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace fourm::server {

struct ServerConfig {
    std::string hostname = "My FourM Server";
    std::string gamemode = "Freeroam";
    std::string tags = "gta4,freeroam,fourm";
    std::string bindIp = "0.0.0.0";
    uint16_t port = 30120;
    uint16_t maxClients = 32;
    std::string password;
    std::string logLevel = "info";
    std::string resourcesDir = "resources";
    std::string bansFile = "config/bans.json";
    int defaultHour = 12;
    int defaultMinute = 0;
    int clockMillisPerMinute = 2000;
    int defaultWeather = 0;
    std::vector<std::string> ensureResources;
    std::unordered_map<std::string, int> adminPermissions; // playerName/ip -> level

    static bool LoadFromFile(const std::string& path, ServerConfig& outCfg);
};

} // namespace fourm::server
