#pragma once

#include <cstddef>
#include <string>

namespace magmapay::crypto {

// SHA-256 hex digest of `input`.
std::string sha256Hex(const std::string& input);

// Raw HMAC-SHA256(key, data) bytes.
std::string hmacSha256(const std::string& key, const std::string& data);

// `n` cryptographically random bytes as lowercase hex (2n chars).
std::string randomHex(std::size_t n);

// Constant-time equality (lengths may differ; still compares safely).
bool constantTimeEquals(const std::string& a, const std::string& b);

// base64url (RFC 4648 §5, no padding) encode/decode.
std::string base64UrlEncode(const std::string& bytes);
bool base64UrlDecode(const std::string& input, std::string& out);

// Standard base64 (RFC 4648 §4, with padding) — e.g. HTTP Basic auth.
std::string base64Encode(const std::string& bytes);

// Hex HMAC-SHA512(key, data) — e.g. Paystack webhook signatures.
std::string hmacSha512Hex(const std::string& key, const std::string& data);

}  // namespace magmapay::crypto
