#include "PasswordHasher.h"
#include "Crypto.h"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdexcept>
#include <vector>

namespace magmapay::auth {
namespace {

constexpr int kIterations = 210000;
constexpr std::size_t kSaltLen = 16;
constexpr std::size_t kKeyLen = 32;

std::string toHex(const unsigned char* data, std::size_t len) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        out[2 * i] = kHex[data[i] >> 4];
        out[2 * i + 1] = kHex[data[i] & 0x0f];
    }
    return out;
}

bool fromHex(const std::string& hex, std::string& out) {
    if (hex.size() % 2 != 0) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.clear();
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nib(hex[i]), lo = nib(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

std::vector<std::string> split(const std::string& s, char delim) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const auto pos = s.find(delim, start);
        if (pos == std::string::npos) {
            parts.push_back(s.substr(start));
            break;
        }
        parts.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

bool derive(const std::string& password, const std::string& salt, int iterations,
            std::string& outKey) {
    outKey.assign(kKeyLen, '\0');
    return PKCS5_PBKDF2_HMAC(password.data(), static_cast<int>(password.size()),
                             reinterpret_cast<const unsigned char*>(salt.data()),
                             static_cast<int>(salt.size()), iterations, EVP_sha256(),
                             static_cast<int>(kKeyLen),
                             reinterpret_cast<unsigned char*>(outKey.data())) == 1;
}

}  // namespace

std::string hashPassword(const std::string& password) {
    std::string salt(kSaltLen, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(salt.data()),
                   static_cast<int>(kSaltLen)) != 1) {
        throw std::runtime_error("RAND_bytes failed");
    }
    std::string key;
    if (!derive(password, salt, kIterations, key)) {
        throw std::runtime_error("PBKDF2 failed");
    }
    return "pbkdf2_sha256$" + std::to_string(kIterations) + "$" +
           toHex(reinterpret_cast<const unsigned char*>(salt.data()), salt.size()) +
           "$" + toHex(reinterpret_cast<const unsigned char*>(key.data()), key.size());
}

bool verifyPassword(const std::string& password, const std::string& stored) {
    const auto parts = split(stored, '$');
    if (parts.size() != 4 || parts[0] != "pbkdf2_sha256") return false;
    int iterations = 0;
    try {
        iterations = std::stoi(parts[1]);
    } catch (...) {
        return false;
    }
    if (iterations < 1000 || iterations > 5000000) return false;
    std::string salt, expected;
    if (!fromHex(parts[2], salt) || !fromHex(parts[3], expected)) return false;
    if (expected.size() != kKeyLen) return false;
    std::string actual;
    if (!derive(password, salt, iterations, actual)) return false;
    return crypto::constantTimeEquals(actual, expected);
}

}  // namespace magmapay::auth
