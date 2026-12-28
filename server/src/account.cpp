#include "fourm_server/logger.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#pragma comment(lib, "bcrypt.lib")

namespace fourm::server {
namespace {
using Salt = std::array<unsigned char, 16>;
using Key = std::array<unsigned char, 32>;
constexpr char prefix[] = "FOURM-PBKDF2-1\n";

bool Derive(const std::string& password, Salt& salt, Key& key) {
    BCRYPT_ALG_HANDLE alg{};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG) < 0)
        return false;
    auto status = BCryptDeriveKeyPBKDF2(alg,
        reinterpret_cast<PUCHAR>(const_cast<char*>(password.data())), static_cast<ULONG>(password.size()),
        salt.data(), static_cast<ULONG>(salt.size()), 600000, key.data(), static_cast<ULONG>(key.size()), 0);
    BCryptCloseAlgorithmProvider(alg, 0);
    return status >= 0;
}
}

// -1 storage failure, 0 denied, 1 registered, 2 returning account.
// Legacy records are read only. Never truncate a pre-existing account.
int CheckAccount(const std::string& name, const std::string& password) {
    if (password.empty() || password.size() > 128 || password.find_first_of("\r\n\0", 0, 3) != std::string::npos)
        return 0;
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path dir = "database/pass";
    fs::create_directories(dir, ec);
    if (ec) return -1;
    auto path = dir / (name + ".password");
    Salt salt{};
    Key key{};
    if (fs::exists(path, ec)) {
        if (!fs::is_regular_file(path, ec) || fs::file_size(path, ec) > 512 || ec) return -1;
        std::ifstream in(path, std::ios::binary);
        if (!in) return -1;
        std::string data((std::istreambuf_iterator<char>(in)), {});
        if (in.bad() || data.empty()) return -1;
        if (!data.starts_with(prefix)) {
            while (!data.empty() && (data.back() == '\n' || data.back() == '\r')) data.pop_back();
            return data == password ? 2 : 0;
        }
        constexpr size_t offset = sizeof(prefix)-1;
        if (data.size() != offset + salt.size() + key.size()) return -1;
        memcpy(salt.data(), data.data()+offset, salt.size());
        if (!Derive(password, salt, key)) return -1;
        unsigned diff = 0;
        for (size_t i = 0; i < key.size(); ++i)
            diff |= key[i] ^ static_cast<unsigned char>(data[offset + salt.size() + i]);
        return diff == 0 ? 2 : 0;
    }
    if (ec || BCryptGenRandom(nullptr, salt.data(), static_cast<ULONG>(salt.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0 ||
        !Derive(password, salt, key)) return -1;
    std::string record(prefix);
    record.append(reinterpret_cast<char*>(salt.data()), salt.size());
    record.append(reinterpret_cast<char*>(key.data()), key.size());
    auto tmp = path;
    tmp += ".tmp." + std::to_string(GetCurrentProcessId());
    HANDLE file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return -1;
    DWORD written = 0;
    bool ok = WriteFile(file, record.data(), static_cast<DWORD>(record.size()), &written, nullptr)
        && written == record.size() && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok && MoveFileW(tmp.c_str(), path.c_str())) return 1;
    DeleteFileW(tmp.c_str());
    return -1;
}
}
