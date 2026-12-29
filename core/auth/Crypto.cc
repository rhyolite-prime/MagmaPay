#include "Crypto.h"
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <stdexcept>

namespace magmapay::crypto {
namespace {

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

}  // namespace

std::string sha256Hex(const std::string& input) {
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    if (EVP_Q_digest(nullptr, "SHA256", nullptr, input.data(), input.size(),
                     digest, &len) != 1) {
        throw std::runtime_error("SHA256 digest failed");
    }
    return toHex(digest, len);
}

std::string hmacSha256(const std::string& key, const std::string& data) {
    unsigned char out[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    if (HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()),
             reinterpret_cast<const unsigned char*>(data.data()), data.size(),
             out, &len) == nullptr) {
        throw std::runtime_error("HMAC-SHA256 failed");
    }
    return std::string(reinterpret_cast<const char*>(out), len);
}

std::string randomHex(std::size_t n) {
    std::string bytes(n, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(bytes.data()),
                   static_cast<int>(n)) != 1) {
        throw std::runtime_error("RAND_bytes failed");
    }
    return toHex(reinterpret_cast<const unsigned char*>(bytes.data()), n);
}

bool constantTimeEquals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) {
        // Still do a same-length compare against ourselves to keep timing
        // roughly uniform, then report mismatch.
        if (!a.empty()) {
            volatile unsigned char sink = 0;
            for (char c : a) sink ^= static_cast<unsigned char>(c);
            (void)sink;
        }
        return false;
    }
    return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
}

std::string base64UrlEncode(const std::string& bytes) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= bytes.size()) {
        const auto v = (static_cast<unsigned int>(static_cast<unsigned char>(bytes[i])) << 16) |
                       (static_cast<unsigned int>(static_cast<unsigned char>(bytes[i + 1])) << 8) |
                       static_cast<unsigned int>(static_cast<unsigned char>(bytes[i + 2]));
        out.push_back(kTable[(v >> 18) & 63]);
        out.push_back(kTable[(v >> 12) & 63]);
        out.push_back(kTable[(v >> 6) & 63]);
        out.push_back(kTable[v & 63]);
        i += 3;
    }
    const std::size_t rem = bytes.size() - i;
    if (rem == 1) {
        const auto v = static_cast<unsigned int>(static_cast<unsigned char>(bytes[i])) << 16;
        out.push_back(kTable[(v >> 18) & 63]);
        out.push_back(kTable[(v >> 12) & 63]);
    } else if (rem == 2) {
        const auto v = (static_cast<unsigned int>(static_cast<unsigned char>(bytes[i])) << 16) |
                       (static_cast<unsigned int>(static_cast<unsigned char>(bytes[i + 1])) << 8);
        out.push_back(kTable[(v >> 18) & 63]);
        out.push_back(kTable[(v >> 12) & 63]);
        out.push_back(kTable[(v >> 6) & 63]);
    }
    return out;
}

bool base64UrlDecode(const std::string& input, std::string& out) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '_') return 63;
        return -1;
    };
    if (input.size() % 4 == 1) return false;
    out.clear();
    std::size_t i = 0;
    while (i + 4 <= input.size()) {
        const int a = val(input[i]), b = val(input[i + 1]);
        const int c = val(input[i + 2]), d = val(input[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return false;
        const auto v = (a << 18) | (b << 12) | (c << 6) | d;
        out.push_back(static_cast<char>((v >> 16) & 0xff));
        out.push_back(static_cast<char>((v >> 8) & 0xff));
        out.push_back(static_cast<char>(v & 0xff));
        i += 4;
    }
    const std::size_t rem = input.size() - i;
    if (rem == 2) {
        const int a = val(input[i]), b = val(input[i + 1]);
        if (a < 0 || b < 0) return false;
        out.push_back(static_cast<char>(((a << 12) | (b << 6)) >> 10));
    } else if (rem == 3) {
        const int a = val(input[i]), b = val(input[i + 1]), c = val(input[i + 2]);
        if (a < 0 || b < 0 || c < 0) return false;
        const auto v = (a << 18) | (b << 12) | (c << 6);
        out.push_back(static_cast<char>((v >> 16) & 0xff));
        out.push_back(static_cast<char>((v >> 8) & 0xff));
    } else if (rem != 0) {
        return false;
    }
    return true;
}

std::string base64Encode(const std::string& bytes) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    while (i < bytes.size()) {
        const std::size_t rem = bytes.size() - i;
        unsigned char b[3] = {0, 0, 0};
        for (std::size_t j = 0; j < rem && j < 3; ++j) {
            b[j] = static_cast<unsigned char>(bytes[i + j]);
        }
        out.push_back(kTable[b[0] >> 2]);
        out.push_back(kTable[((b[0] & 3) << 4) | (b[1] >> 4)]);
        out.push_back(rem > 1 ? kTable[((b[1] & 15) << 2) | (b[2] >> 6)] : '=');
        out.push_back(rem > 2 ? kTable[b[2] & 63] : '=');
        i += 3;
    }
    return out;
}

std::string hmacSha512Hex(const std::string& key, const std::string& data) {
    unsigned char out[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    if (HMAC(EVP_sha512(), key.data(), static_cast<int>(key.size()),
             reinterpret_cast<const unsigned char*>(data.data()), data.size(),
             out, &len) == nullptr) {
        throw std::runtime_error("HMAC-SHA512 failed");
    }
    return toHex(out, len);
}

}  // namespace magmapay::crypto
