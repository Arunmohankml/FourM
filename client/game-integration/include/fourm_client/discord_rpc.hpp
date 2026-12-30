#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "nlohmann/json.hpp"
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

namespace fourm::client {

class DiscordRpcClient {
public:
    explicit DiscordRpcClient(std::string appId = "1234567890123456789")
        : appId_(std::move(appId)), startEpoch_(static_cast<int64_t>(std::time(nullptr))) {}

    ~DiscordRpcClient() { Close(); }

    void SetAppId(const std::string& appId) {
        if (appId.empty() || appId == appId_) return;
        appId_ = appId;
        Close();
        nextRetryMs_ = 0;
    }

    void SetEnabled(bool enabled) {
        enabled_ = enabled;
        if (!enabled_) Close();
    }

    void SetShowCharacterName(bool show) { showCharName_ = show; }

    void UpdatePresence(const std::string& serverName,
                        const std::string& serverAddr,
                        int playerCount,
                        int maxPlayers,
                        const std::string& characterName,
                        const std::string& activityText) {
        if (!enabled_) return;
        uint64_t now = GetTickCount64();
        if (now - lastUpdateMs_ < 4000) return;
        lastUpdateMs_ = now;

        if (!EnsureConnected()) return;

        std::string details = serverName.empty() ? "FourM Liberty City" : serverName;
        std::string state = activityText.empty() ? "Exploring Liberty City" : activityText;
        if (showCharName_ && !characterName.empty()) {
            state = characterName + " - " + state;
        }
        if (playerCount > 0) {
            state += " (" + std::to_string(playerCount) + "/" + std::to_string(maxPlayers > 0 ? maxPlayers : 32) + ")";
        }

        nlohmann::json activity = {
            {"details", details},
            {"state", state},
            {"timestamps", {{"start", startEpoch_}}},
            {"assets", {
                {"large_image", "fourm_logo"},
                {"large_text", "FourM - GTA IV Multiplayer"}
            }}
        };
        if (!serverAddr.empty()) {
            activity["buttons"] = nlohmann::json::array({
                {{"label", "Join Server"}, {"url", "fourm://connect/" + serverAddr}}
            });
        }

        nlohmann::json frame = {
            {"cmd", "SET_ACTIVITY"},
            {"args", {
                {"pid", static_cast<uint32_t>(GetCurrentProcessId())},
                {"activity", activity}
            }},
            {"nonce", std::to_string(nonce_++)}
        };
        if (!SendFrame(1, frame.dump())) {
            Close();
        }
    }

    void Close() {
        if (pipe_ != INVALID_HANDLE_VALUE) {
            CloseHandle(pipe_);
            pipe_ = INVALID_HANDLE_VALUE;
        }
        handshaked_ = false;
    }

private:
    bool EnsureConnected() {
        if (pipe_ != INVALID_HANDLE_VALUE && handshaked_) return true;
        uint64_t now = GetTickCount64();
        if (now < nextRetryMs_) return false;
        nextRetryMs_ = now + 10000;

        for (int i = 0; i < 10; ++i) {
            char pipeName[64];
            std::snprintf(pipeName, sizeof(pipeName), "\\\\.\\pipe\\discord-ipc-%d", i);
            HANDLE h = CreateFileA(pipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                pipe_ = h;
                break;
            }
        }
        if (pipe_ == INVALID_HANDLE_VALUE) return false;

        nlohmann::json hs = {{"v", 1}, {"client_id", appId_}};
        if (!SendFrame(0, hs.dump())) {
            Close();
            return false;
        }
        handshaked_ = true;
        return true;
    }

    bool SendFrame(uint32_t opcode, const std::string& json) {
        if (pipe_ == INVALID_HANDLE_VALUE) return false;
        struct Header { uint32_t op; uint32_t len; } hdr{opcode, static_cast<uint32_t>(json.size())};
        DWORD written = 0;
        if (!WriteFile(pipe_, &hdr, sizeof(hdr), &written, nullptr) || written != sizeof(hdr)) return false;
        if (!WriteFile(pipe_, json.data(), hdr.len, &written, nullptr) || written != hdr.len) return false;
        return true;
    }

    std::string appId_;
    int64_t startEpoch_ = 0;
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    bool enabled_ = true;
    bool showCharName_ = true;
    bool handshaked_ = false;
    uint64_t lastUpdateMs_ = 0;
    uint64_t nextRetryMs_ = 0;
    uint64_t nonce_ = 1;
};

} // namespace fourm::client
