#include "fourm_server/config.hpp"

#include <algorithm>
#include <charconv>
#include <stdexcept>
#include <fstream>
#include <sstream>

namespace fourm::server {

namespace {
int ConfigInt(const std::string& value, int low = INT_MIN, int high = INT_MAX) {
    int number = 0;
    auto end = value.data() + value.size();
    auto parsed = std::from_chars(value.data(), end, number);
    if (parsed.ec != std::errc{} || parsed.ptr != end || number < low || number > high)
        throw std::invalid_argument("Invalid numeric configuration");
    return number;
}

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::vector<std::string> TokenizeCfgLine(const std::string& line) {
    std::vector<std::string> tokens;
    std::string cur;
    bool inQuotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '"' ) {
            inQuotes = !inQuotes;
            continue;
        }
        if (!inQuotes && (c == '#' || (c == '/' && i + 1 < line.size() && line[i + 1] == '/'))) {
            break;
        }
        if (!inQuotes && std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) {
                tokens.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) tokens.push_back(cur);
    return tokens;
}
} // namespace

bool ServerConfig::LoadFromFile(const std::string& path, ServerConfig& outCfg) {
    std::ifstream f(path);
    if (!f.is_open()) {
        return false;
    }

    bool isYaml = (path.size() >= 4 && (path.substr(path.size() - 4) == ".yml" ||
                  (path.size() >= 5 && path.substr(path.size() - 5) == ".yaml")));
    if (isYaml) {
        std::string line;
        bool inAutoStart = false;
        while (std::getline(f, line)) {
            std::string t = Trim(line);
            if (t.empty() || t[0] == '#') continue;
            if (t.rfind("- ", 0) == 0 && inAutoStart) {
                std::string res = Trim(t.substr(2));
                if (!res.empty()) outCfg.ensureResources.push_back(res);
                continue;
            }
            inAutoStart = false;
            auto colon = t.find(':');
            if (colon == std::string::npos) continue;
            std::string k = Trim(t.substr(0, colon));
            std::string v = Trim(t.substr(colon + 1));
            if (v.size() >= 2 && ((v.front() == '"' && v.back() == '"') || (v.front() == '\'' && v.back() == '\''))) {
                v = v.substr(1, v.size() - 2);
            }
            if (k == "AutoStartResources") inAutoStart = true;
            else if (k == "ListenPort" && !v.empty()) outCfg.port = static_cast<uint16_t>(ConfigInt(v, 1, 65535));
            else if (k == "BindIP" && !v.empty()) outCfg.bindIp = v;
            else if (k == "Hostname" && !v.empty()) outCfg.hostname = v;
            else if (k == "MaxPlayers" && !v.empty()) outCfg.maxClients = static_cast<uint16_t>(std::clamp(ConfigInt(v), 1, 64));
            else if (k == "Password") outCfg.password = v;
        }
        return true;
    }

    std::string line;
    while (std::getline(f, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == '#') continue;

        auto tok = TokenizeCfgLine(line);
        if (tok.empty()) continue;

        const std::string& key = tok[0];
        if (key == "sv_hostname" && tok.size() >= 2) {
            outCfg.hostname = tok[1];
        } else if (key == "sv_gamemode" && tok.size() >= 2) {
            outCfg.gamemode = tok[1];
        } else if (key == "sv_tags" && tok.size() >= 2) {
            outCfg.tags = tok[1];
        } else if (key == "sv_bindip" && tok.size() >= 2) {
            outCfg.bindIp = tok[1];
        } else if (key == "sv_port" && tok.size() >= 2) {
            int p = ConfigInt(tok[1], 1, 65535);
            if (p > 0 && p <= 65535) outCfg.port = static_cast<uint16_t>(p);
        } else if (key == "sv_maxclients" && tok.size() >= 2) {
            int m = ConfigInt(tok[1], 1, 64);
            if (m > 0 && m <= 64) outCfg.maxClients = static_cast<uint16_t>(m);
        } else if (key == "sv_password" && tok.size() >= 2) {
            outCfg.password = tok[1];
        } else if (key == "sv_logLevel" && tok.size() >= 2) {
            outCfg.logLevel = tok[1];
        } else if (key == "sv_resourcesDir" && tok.size() >= 2) {
            outCfg.resourcesDir = tok[1];
        } else if (key == "sv_time" && tok.size() >= 3) {
            outCfg.defaultHour = std::clamp(ConfigInt(tok[1]), 0, 23);
            outCfg.defaultMinute = std::clamp(ConfigInt(tok[2]), 0, 59);
        } else if (key == "sv_clock_millis_per_minute" && tok.size() >= 2) {
            outCfg.clockMillisPerMinute = std::clamp(ConfigInt(tok[1]), 0, 60000);
        } else if (key == "sv_weather" && tok.size() >= 2) {
            outCfg.defaultWeather = std::clamp(ConfigInt(tok[1]), 0, 9);
        } else if ((key == "ensure" || key == "start") && tok.size() >= 2) {
            outCfg.ensureResources.push_back(tok[1]);
        } else if (key == "add_admin" && tok.size() >= 3) {
            outCfg.adminPermissions[tok[1]] = ConfigInt(tok[2]);
        }
    }
    return true;
}

} // namespace fourm::server
