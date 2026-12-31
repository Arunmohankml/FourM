#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fourm::pack {

constexpr uint32_t kPackMagic = 0x314B5046u; // "FPK1"
constexpr uint32_t kPackVersion = 1u;

struct PackInputEntry {
    std::string relPath;
    std::string data;
    uint64_t hash = 0;
};

struct PackTocEntry {
    std::string relPath;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint64_t hash = 0;
};

inline uint64_t DeriveKeyState(const std::string& resourceName, uint64_t salt = 0x9E3779B97F4A7C15ULL) {
    uint64_t h = 14695981039346656037ULL ^ salt;
    for (unsigned char c : resourceName) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h ? h : 0xD1B54A32D192ED03ULL;
}

inline void CryptBuffer(uint8_t* data, size_t len, uint64_t& state) {
    // Fast deterministic SplitMix64 keystream (zero external deps, symmetric encrypt/decrypt).
    for (size_t i = 0; i < len; i += 8) {
        state += 0x9E3779B97F4A7C15ULL;
        uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z = z ^ (z >> 31);
        for (size_t k = 0; k < 8 && (i + k) < len; ++k) {
            data[i + k] ^= static_cast<uint8_t>((z >> (k * 8)) & 0xFFu);
        }
    }
}

inline uint64_t Fnv1a64(const void* data, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

inline bool WriteEncryptedPack(const std::filesystem::path& outPath,
                               const std::string& resourceName,
                               const std::vector<PackInputEntry>& entries,
                               uint64_t salt = 0x9E3779B97F4A7C15ULL) {
    std::error_code ec;
    std::filesystem::create_directories(outPath.parent_path(), ec);
    std::filesystem::path tmpPath = outPath;
    tmpPath += ".tmp";

    std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) return false;

    uint32_t magic = kPackMagic;
    uint32_t ver = kPackVersion;
    uint32_t count = static_cast<uint32_t>(entries.size());
    uint32_t flags = 1u; // bit 0 = encrypted payload
    out.write(reinterpret_cast<const char*>(&magic), 4);
    out.write(reinterpret_cast<const char*>(&ver), 4);
    out.write(reinterpret_cast<const char*>(&count), 4);
    out.write(reinterpret_cast<const char*>(&flags), 4);

    // Serialize encrypted payload buffer first so TOC offsets are exact.
    std::vector<PackTocEntry> toc;
    toc.reserve(entries.size());
    uint64_t relOffset = 0;
    for (const auto& e : entries) {
        uint64_t h = e.hash ? e.hash : Fnv1a64(e.data.data(), e.data.size());
        toc.push_back({e.relPath, relOffset, e.data.size(), h});
        relOffset += e.data.size();
    }

    // Encrypt TOC count entries then payload with independent streams.
    for (const auto& t : toc) {
        uint16_t pathLen = static_cast<uint16_t>(t.relPath.size());
        out.write(reinterpret_cast<const char*>(&pathLen), 2);
        out.write(t.relPath.data(), pathLen);
        out.write(reinterpret_cast<const char*>(&t.offset), 8);
        out.write(reinterpret_cast<const char*>(&t.size), 8);
        out.write(reinterpret_cast<const char*>(&t.hash), 8);
    }

    uint64_t keyState = DeriveKeyState(resourceName, salt);
    for (const auto& e : entries) {
        if (e.data.empty()) continue;
        std::string enc = e.data;
        CryptBuffer(reinterpret_cast<uint8_t*>(enc.data()), enc.size(), keyState);
        out.write(enc.data(), static_cast<std::streamsize>(enc.size()));
    }
    out.close();
    if (!out.good()) return false;

    std::filesystem::rename(tmpPath, outPath, ec);
    return !ec;
}

inline bool ReadEncryptedPack(const std::filesystem::path& inPath,
                              const std::string& resourceName,
                              std::vector<PackInputEntry>& outEntries,
                              uint64_t salt = 0x9E3779B97F4A7C15ULL) {
    outEntries.clear();
    std::ifstream in(inPath, std::ios::binary);
    if (!in.is_open()) return false;

    uint32_t magic = 0, ver = 0, count = 0, flags = 0;
    in.read(reinterpret_cast<char*>(&magic), 4);
    in.read(reinterpret_cast<char*>(&ver), 4);
    in.read(reinterpret_cast<char*>(&count), 4);
    in.read(reinterpret_cast<char*>(&flags), 4);
    if (!in.good() || magic != kPackMagic || ver != kPackVersion || count > 100000u) return false;

    std::vector<PackTocEntry> toc;
    toc.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t pathLen = 0;
        in.read(reinterpret_cast<char*>(&pathLen), 2);
        if (!in.good() || pathLen == 0 || pathLen > 1024) return false;
        std::string path(pathLen, '\0');
        in.read(path.data(), pathLen);
        PackTocEntry t;
        t.relPath = std::move(path);
        in.read(reinterpret_cast<char*>(&t.offset), 8);
        in.read(reinterpret_cast<char*>(&t.size), 8);
        in.read(reinterpret_cast<char*>(&t.hash), 8);
        if (!in.good()) return false;
        toc.push_back(std::move(t));
    }

    uint64_t keyState = DeriveKeyState(resourceName, salt);
    for (const auto& t : toc) {
        std::string buf(static_cast<size_t>(t.size), '\0');
        if (t.size > 0) {
            in.read(buf.data(), static_cast<std::streamsize>(t.size));
            if (!in.good()) return false;
            if (flags & 1u) {
                CryptBuffer(reinterpret_cast<uint8_t*>(buf.data()), buf.size(), keyState);
            }
        }
        if (Fnv1a64(buf.data(), buf.size()) != t.hash) return false;
        outEntries.push_back({t.relPath, std::move(buf), t.hash});
    }
    return true;
}

} // namespace fourm::pack
