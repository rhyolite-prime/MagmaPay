#include "TotpService.h"
#include "Crypto.h"
#include <cstdlib>
#include <drogon/drogon.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <array>
#include <cstdio>
#include <stdexcept>

namespace magmapay::auth::totp {
namespace {

bool fromHex(const std::string& hex, std::string& out) {
    if (hex.size() % 2 != 0) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.clear();
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nib(hex[i]), lo = nib(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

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

std::string uriEncode(const std::string& in, bool keepColon) {
    std::string out;
    char buf[4];
    for (unsigned char c : in) {
        const bool unreserved =
            (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~' ||
            c == '@' || (keepColon && c == ':');
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else {
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

}  // namespace

std::string encryptionKeyHex() {
    // Externalized-secret path (Phase 8): the vault/KMS-injected
    // MAGMAPAY_TOTP_KEY environment variable wins over the config file,
    // so the separate TOTP key never has to live in config plaintext.
    // Env is checked first so the override also works before the Drogon
    // app config is loaded. Absent/invalid still fails closed below.
    if (const char* env = std::getenv("MAGMAPAY_TOTP_KEY")) {
        const std::string key(env);
        std::string decoded;
        if (key.size() != 64 || !fromHex(key, decoded) || decoded.size() != 32) {
            throw std::runtime_error(
                "MAGMAPAY_TOTP_KEY must be 64 hex characters (32 bytes)");
        }
        return key;
    }
    const auto cfg = drogon::app().getCustomConfig();
    if (!cfg.isObject() || !cfg.isMember("TOTP_KEY") ||
        !cfg["TOTP_KEY"].isString()) {
        throw std::runtime_error(
            "TOTP_KEY is not configured (custom_config.TOTP_KEY must be a "
            "stable 64-character hex key)");
    }
    const std::string key = cfg["TOTP_KEY"].asString();
    std::string decoded;
    if (key.size() != 64 || !fromHex(key, decoded) || decoded.size() != 32) {
        throw std::runtime_error("TOTP_KEY must be 64 hex characters (32 bytes)");
    }
    return key;
}

std::string base32Encode(const std::string& bytes) {
    static constexpr char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    std::string out;
    std::size_t i = 0;
    while (i < bytes.size()) {
        const std::size_t rem = bytes.size() - i;
        unsigned char b[5] = {0, 0, 0, 0, 0};
        for (std::size_t j = 0; j < rem && j < 5; ++j) {
            b[j] = static_cast<unsigned char>(bytes[i + j]);
        }
        const auto take = rem >= 5 ? 8 : (rem == 4 ? 7 : rem == 3 ? 5 : rem == 2 ? 4 : 2);
        if (rem >= 5) {
            out.push_back(kTable[(b[0] >> 3) & 31]);
            out.push_back(kTable[((b[0] & 7) << 2) | ((b[1] >> 6) & 3)]);
            out.push_back(kTable[(b[1] >> 1) & 31]);
            out.push_back(kTable[((b[1] & 1) << 4) | ((b[2] >> 4) & 15)]);
            out.push_back(kTable[((b[2] & 15) << 1) | ((b[3] >> 7) & 1)]);
            out.push_back(kTable[(b[3] >> 2) & 31]);
            out.push_back(kTable[((b[3] & 3) << 3) | ((b[4] >> 5) & 7)]);
            out.push_back(kTable[b[4] & 31]);
        } else {
            // Generic bit-stream fallback for the final partial group.
            uint64_t acc = 0;
            for (std::size_t j = 0; j < rem; ++j) acc = (acc << 8) | b[j];
            const int totalBits = static_cast<int>(rem) * 8;
            for (std::size_t k = 0; k < take; ++k) {
                const int shift = totalBits - 5 * static_cast<int>(k + 1);
                uint32_t idx = 0;
                if (shift >= 0) {
                    idx = static_cast<uint32_t>((acc >> shift) & 31);
                } else {
                    idx = static_cast<uint32_t>((acc << (-shift)) & 31);
                }
                out.push_back(kTable[idx]);
            }
        }
        i += 5;
    }
    return out;
}

bool base32Decode(const std::string& input, std::string& out) {
    out.clear();
    uint32_t acc = 0;
    int bits = 0;
    for (char raw : input) {
        if (raw == '=' || raw == ' ' || raw == '-' || raw == '\n') continue;
        const char c = (raw >= 'a' && raw <= 'z') ? static_cast<char>(raw - 'a' + 'A') : raw;
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= '2' && c <= '7') v = c - '2' + 26;
        if (v < 0) return false;
        acc = (acc << 5) | static_cast<uint32_t>(v);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> bits) & 0xff));
        }
    }
    // Dangling >= 5 bits means the length cannot come from a valid unpadded
    // encoding (length mod 8 in {1, 3, 6}); reject rather than guess.
    if (bits >= 5) return false;
    return true;
}

std::string generateSecretBase32() {
    std::string bytes(20, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char*>(bytes.data()), 20) != 1) {
        throw std::runtime_error("RAND_bytes failed");
    }
    return base32Encode(bytes);
}

std::string codeAtCounter(const std::string& secretBytes, int64_t counter) {
    unsigned char msg[8];
    const uint64_t c = static_cast<uint64_t>(counter);
    for (int i = 7; i >= 0; --i) msg[i] = static_cast<unsigned char>((c >> ((7 - i) * 8)) & 0xff);
    unsigned char hs[EVP_MAX_MD_SIZE];
    unsigned int hsLen = 0;
    if (HMAC(EVP_sha1(), secretBytes.data(), static_cast<int>(secretBytes.size()),
             msg, sizeof(msg), hs, &hsLen) == nullptr) {
        throw std::runtime_error("HMAC-SHA1 failed");
    }
    const unsigned int offset = hs[hsLen - 1] & 0x0f;
    const unsigned int binary =
        ((static_cast<unsigned int>(hs[offset]) & 0x7f) << 24) |
        (static_cast<unsigned int>(hs[offset + 1]) << 16) |
        (static_cast<unsigned int>(hs[offset + 2]) << 8) |
        (static_cast<unsigned int>(hs[offset + 3]));
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%06u", binary % 1000000u);
    return buf;
}

int64_t verifyCounter(const std::string& secretBytes, const std::string& code,
                      int64_t nowSeconds) {
    std::string clean;
    for (char c : code) {
        if (c != ' ' && c != '-') clean.push_back(c);
    }
    if (clean.size() != 6 ||
        clean.find_first_not_of("0123456789") != std::string::npos) {
        return -1;
    }
    const int64_t base = nowSeconds / 30;
    for (const int64_t drift : {-1, 0, 1}) {
        const int64_t counter = base + drift;
        if (counter < 0) continue;
        if (crypto::constantTimeEquals(codeAtCounter(secretBytes, counter), clean)) {
            return counter;
        }
    }
    return -1;
}

std::string sealSecret(const std::string& base32Secret, const std::string& aad) {
    std::string keyBytes;
    fromHex(encryptionKeyHex(), keyBytes);
    unsigned char nonce[12];
    if (RAND_bytes(nonce, sizeof(nonce)) != 1) {
        throw std::runtime_error("RAND_bytes failed");
    }
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(
        EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
    if (!ctx) throw std::runtime_error("EVP_CIPHER_CTX_new failed");
    if (EVP_EncryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN, sizeof(nonce), nullptr) != 1 ||
        EVP_EncryptInit_ex(ctx.get(), nullptr, nullptr,
                           reinterpret_cast<const unsigned char*>(keyBytes.data()),
                           nonce) != 1) {
        throw std::runtime_error("GCM init failed");
    }
    int len = 0;
    if (!aad.empty() &&
        EVP_EncryptUpdate(ctx.get(), nullptr, &len,
                          reinterpret_cast<const unsigned char*>(aad.data()),
                          static_cast<int>(aad.size())) != 1) {
        throw std::runtime_error("GCM AAD failed");
    }
    std::string cipher(base32Secret.size() + 16, '\0');
    int cipherLen = 0;
    if (EVP_EncryptUpdate(ctx.get(),
                          reinterpret_cast<unsigned char*>(cipher.data()), &cipherLen,
                          reinterpret_cast<const unsigned char*>(base32Secret.data()),
                          static_cast<int>(base32Secret.size())) != 1) {
        throw std::runtime_error("GCM encrypt failed");
    }
    cipher.resize(static_cast<std::size_t>(cipherLen));
    unsigned char tail[16];
    if (EVP_EncryptFinal_ex(ctx.get(), tail, &len) != 1) {
        throw std::runtime_error("GCM final failed");
    }
    unsigned char tag[16];
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_GET_TAG, sizeof(tag), tag) != 1) {
        throw std::runtime_error("GCM tag failed");
    }
    return "v1:" + toHex(nonce, sizeof(nonce)) + ":" + toHex(tag, sizeof(tag)) + ":" +
           toHex(reinterpret_cast<const unsigned char*>(cipher.data()), cipher.size());
}

std::string openSecret(const std::string& sealed, const std::string& aad) {
    const auto parts = split(sealed, ':');
    if (parts.size() != 4 || parts[0] != "v1") {
        throw std::runtime_error("Malformed sealed secret");
    }
    std::string nonce, tag, cipher;
    if (!fromHex(parts[1], nonce) || nonce.size() != 12 ||
        !fromHex(parts[2], tag) || tag.size() != 16 ||
        !fromHex(parts[3], cipher)) {
        throw std::runtime_error("Malformed sealed secret");
    }
    std::string keyBytes;
    fromHex(encryptionKeyHex(), keyBytes);
    std::unique_ptr<EVP_CIPHER_CTX, decltype(&EVP_CIPHER_CTX_free)> ctx(
        EVP_CIPHER_CTX_new(), &EVP_CIPHER_CTX_free);
    if (!ctx) throw std::runtime_error("EVP_CIPHER_CTX_new failed");
    if (EVP_DecryptInit_ex(ctx.get(), EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_IVLEN,
                            static_cast<int>(nonce.size()), nullptr) != 1 ||
        EVP_DecryptInit_ex(ctx.get(), nullptr, nullptr,
                           reinterpret_cast<const unsigned char*>(keyBytes.data()),
                           reinterpret_cast<const unsigned char*>(nonce.data())) != 1) {
        throw std::runtime_error("GCM init failed");
    }
    int len = 0;
    if (!aad.empty() &&
        EVP_DecryptUpdate(ctx.get(), nullptr, &len,
                          reinterpret_cast<const unsigned char*>(aad.data()),
                          static_cast<int>(aad.size())) != 1) {
        throw std::runtime_error("GCM AAD failed");
    }
    std::string plain(cipher.size() + 16, '\0');
    int plainLen = 0;
    if (EVP_DecryptUpdate(ctx.get(),
                          reinterpret_cast<unsigned char*>(plain.data()), &plainLen,
                          reinterpret_cast<const unsigned char*>(cipher.data()),
                          static_cast<int>(cipher.size())) != 1) {
        throw std::runtime_error("GCM decrypt failed");
    }
    plain.resize(static_cast<std::size_t>(plainLen));
    if (EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_GCM_SET_TAG,
                            static_cast<int>(tag.size()),
                            const_cast<char*>(tag.data())) != 1) {
        throw std::runtime_error("GCM tag set failed");
    }
    unsigned char tail[16];
    if (EVP_DecryptFinal_ex(ctx.get(), tail, &len) != 1) {
        // Authentication failed (tamper, wrong key, wrong AAD).
        throw std::runtime_error("GCM authentication failed");
    }
    return plain;
}

std::string otpauthUri(const std::string& base32Secret, const std::string& issuer,
                       const std::string& accountLabel) {
    // accountLabel is "<issuer-prefix>:<account>" by construction; encode the
    // account part, keep the separating colon literal.
    std::string label = uriEncode(accountLabel, true);
    return "otpauth://totp/" + label + "?secret=" + base32Secret +
           "&issuer=" + uriEncode(issuer, false) +
           "&algorithm=SHA1&digits=6&period=30";
}

}  // namespace magmapay::auth::totp
