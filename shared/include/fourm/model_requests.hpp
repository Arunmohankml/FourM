#pragma once
#include <array>
#include <cstdint>

namespace fourm {
// Only suppress duplicate pending requests. GTA remains authoritative for residency.
class ModelRequests {
    struct Entry { uint32_t model{}; uint64_t retryAt{}; };
    std::array<Entry,128> entries_{};
public:
    bool Due(uint32_t model, uint64_t now) {
        auto& entry = entries_[model % entries_.size()];
        if (entry.model == model && now < entry.retryAt) return false;
        entry = {model, now + 200};
        return true;
    }
    void Loaded(uint32_t model) {
        auto& entry = entries_[model % entries_.size()];
        if (entry.model == model) entry = {};
    }
};
}
