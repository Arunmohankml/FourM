#include "fourm/udp_socket.hpp"

namespace fourm {

void ReliablePeer::TrackOutgoingReliable(uint16_t seq, const std::vector<uint8_t>& rawPacket, uint64_t nowMs) {
    PendingReliable p;
    p.seq = seq;
    p.lastSentMs = nowMs;
    p.retries = 0;
    p.rawPacket = rawPacket;
    pending_.push_back(std::move(p));
}

void ReliablePeer::ProcessIncomingAck(uint16_t ackSeq, uint64_t nowMs) {
    while (!pending_.empty()) {
        const auto& front = pending_.front();
        if (front.seq == ackSeq || SeqGreater(ackSeq, front.seq)) {
            if (front.seq == ackSeq && !front.retries && nowMs >= front.lastSentMs) {
                rttMs_ = static_cast<uint32_t>(nowMs - front.lastSentMs);
            }
            pending_.pop_front();
        } else {
            break;
        }
    }
}

bool ReliablePeer::AcceptIncomingReliable(uint16_t seq) {
    // Go-back-N: ACK only the contiguous prefix. Later packets remain in
    // the sender's retransmit queue until the missing event has arrived.
    if (ordered_ && seq != static_cast<uint16_t>(remoteSeq_ + 1)) return false;
    if (!hasRemoteSeq_) {
        hasRemoteSeq_ = true;
        remoteSeq_ = seq;
        return true;
    }
    if (SeqGreater(seq, remoteSeq_)) {
        remoteSeq_ = seq;
        return true;
    }
    return false;
}

bool ReliablePeer::AcceptIncomingUnreliable(uint16_t seq) {
    if (!hasRemoteUnrelSeq_) {
        hasRemoteUnrelSeq_ = true;
        remoteUnrelSeq_ = seq;
        return true;
    }
    if (SeqGreater(seq, remoteUnrelSeq_)) {
        if (ordered_) gaps_ += static_cast<uint16_t>(seq - remoteUnrelSeq_ - 1);
        remoteUnrelSeq_ = seq;
        return true;
    }
    return false;
}

std::vector<std::vector<uint8_t>> ReliablePeer::CollectRetransmits(uint64_t nowMs, uint64_t rtoMs) {
    std::vector<std::vector<uint8_t>> out;
    for (auto& item : pending_) {
        if (nowMs - item.lastSentMs >= rtoMs && item.retries < 8) {
            item.lastSentMs = nowMs;
            item.retries++;
            ++retries_;
            out.push_back(item.rawPacket);
        }
    }
    std::erase_if(pending_, [&](const PendingReliable& item) {
        bool expired = item.retries >= 8 && nowMs - item.lastSentMs >= rtoMs;
        if (expired && ordered_) failed_ = true;
        return expired;
    });
    return out;
}

} // namespace fourm
