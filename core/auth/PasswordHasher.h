#pragma once

#include <string>

namespace magmapay::auth {

// Password hashing: PBKDF2-HMAC-SHA256 (OpenSSL), 210k iterations, 16-byte
// random salt, 32-byte derived key.
// Stored format: pbkdf2_sha256$<iterations>$<salt_hex>$<hash_hex>
std::string hashPassword(const std::string& password);
bool verifyPassword(const std::string& password, const std::string& stored);

}  // namespace magmapay::auth
