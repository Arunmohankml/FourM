#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace fourm {

struct Endpoint {
    uint32_t ipv4NetworkOrder = 0;
    uint16_t portNetworkOrder = 0;

    bool operator==(const Endpoint& o) const {
        return ipv4NetworkOrder == o.ipv4NetworkOrder && portNetworkOrder == o.portNetworkOrder;
    }

    std::string ToString() const;
    static bool FromHostPort(const std::string& host, uint16_t port, Endpoint& out);
};

struct EndpointHash {
    size_t operator()(const Endpoint& e) const {
        return (static_cast<size_t>(e.ipv4NetworkOrder) << 16) ^ e.portNetworkOrder;
    }
};

class UdpSocket {
public:
    UdpSocket() = default;
    ~UdpSocket();

    UdpSocket(const UdpSocket&) = delete;
    UdpSocket& operator=(const UdpSocket&) = delete;

    bool Open(uint16_t bindPort, bool nonBlocking = true, const std::string& bindIp = "0.0.0.0");
    void Close();
    bool IsOpen() const;

    bool SendTo(const Endpoint& dst, const uint8_t* data, size_t len);
    int RecvFrom(Endpoint& src, uint8_t* buf, size_t bufLen);

    static bool InitPlatform();
    static void ShutdownPlatform();
    static uint64_t NowMs();

private:
    uintptr_t sock_ = static_cast<uintptr_t>(-1);
};

struct PendingReliable {
    uint16_t seq = 0;
    uint64_t lastSentMs = 0;
    uint32_t retries = 0;
    std::vector<uint8_t> rawPacket;
};

inline bool SeqGreater(uint16_t s1, uint16_t s2) {
    return ((s1 > s2) && (s1 - s2 <= 32768)) || ((s1 < s2) && (s2 - s1 > 32768));
}

class ReliablePeer {
public:
    void UseOrdered() { ordered_ = true; }
    bool Ordered() const { return ordered_; }
    bool Failed() const { return failed_; }
    uint32_t Retries() const { return retries_; }
    uint32_t SequenceGaps() const { return gaps_; }
    uint16_t NextSnapshotSeq() { return ordered_ ? ++snapshotSeq_ : NextSendSeq(); }
    uint16_t NextSendSeq() { return ++localSeq_; }
    uint16_t LastRemoteSeq() const { return remoteSeq_; }
    bool HasRemoteSeq() const { return hasRemoteSeq_; }

    void TrackOutgoingReliable(uint16_t seq, const std::vector<uint8_t>& rawPacket, uint64_t nowMs);
    void ProcessIncomingAck(uint16_t ackSeq, uint64_t nowMs);
    bool AcceptIncomingReliable(uint16_t seq);
    bool AcceptIncomingUnreliable(uint16_t seq);

    std::vector<std::vector<uint8_t>> CollectRetransmits(uint64_t nowMs, uint64_t rtoMs = 120);
    uint32_t GetRttMs() const { return rttMs_; }

private:
    bool ordered_ = false, failed_ = false;
    uint32_t retries_ = 0, gaps_ = 0;
    uint16_t snapshotSeq_ = 0;
    uint16_t localSeq_ = 0;
    uint16_t remoteSeq_ = 0;
    bool hasRemoteSeq_ = false;
    uint16_t remoteUnrelSeq_ = 0;
    bool hasRemoteUnrelSeq_ = false;
    uint32_t rttMs_ = 0;
    std::deque<PendingReliable> pending_;
};

template <typename SnapshotT>
class SnapshotInterpolator {
public:
    void Clear() { buffer_.clear(); }
    size_t Size() const { return buffer_.size(); }

    void Push(uint32_t timestampMs, const SnapshotT& snap) {
        if (!buffer_.empty()) {
            uint32_t last = buffer_.back().first;
            // Handle sender clock reset or large gap cleanly instead of stalling forever
            if ((timestampMs < last && last - timestampMs > 2000u) || (timestampMs > last && timestampMs - last > 2500u)) {
                buffer_.clear();
            } else if (timestampMs <= last) {
                return;
            }
        }
        buffer_.emplace_back(timestampMs, snap);
        while (buffer_.size() > 32) {
            buffer_.pop_front();
        }
    }

    bool Sample(uint32_t renderTimeMs, SnapshotT& a, SnapshotT& b, float& alpha, float* outExtrapSec = nullptr, uint32_t maxExtrapMs = 120) const {
        if (outExtrapSec) *outExtrapSec = 0.0f;
        if (buffer_.empty()) return false;
        if (buffer_.size() == 1 || renderTimeMs <= buffer_.front().first) {
            a = b = buffer_.front().second;
            alpha = 0.0f;
            return true;
        }
        if (renderTimeMs >= buffer_.back().first) {
            a = b = buffer_.back().second;
            alpha = 1.0f;
            if (outExtrapSec) {
                uint32_t leadMs = renderTimeMs - buffer_.back().first;
                if (leadMs > maxExtrapMs) leadMs = maxExtrapMs;
                *outExtrapSec = static_cast<float>(leadMs) * 0.001f;
            }
            return true;
        }
        for (size_t i = 0; i + 1 < buffer_.size(); ++i) {
            if (renderTimeMs >= buffer_[i].first && renderTimeMs <= buffer_[i + 1].first) {
                a = buffer_[i].second;
                b = buffer_[i + 1].second;
                const uint32_t span = buffer_[i + 1].first - buffer_[i].first;
                alpha = span > 0 ? static_cast<float>(renderTimeMs - buffer_[i].first) / static_cast<float>(span) : 0.0f;
                return true;
            }
        }
        return false;
    }

private:
    std::deque<std::pair<uint32_t, SnapshotT>> buffer_;
};

} // namespace fourm
