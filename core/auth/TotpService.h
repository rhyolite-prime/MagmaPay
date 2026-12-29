#pragma once

#include <cstdint>
#include <string>

namespace magmapay::auth::totp {

// Stable 64-char hex TOTP encryption key from custom_config.TOTP_KEY.
// Throws std::runtime_error when missing/invalid (fail closed — required MFA
// must never silently disable). Never the JWT signing key.
std::string encryptionKeyHex();

// RFC 4648 base32 (no padding), alphabets A-Z2-7.
std::string base32Encode(const std::string& bytes);
bool base32Decode(const std::string& input, std::string& out);  // out = raw bytes

// 20 random bytes, base32-encoded (the TOTP shared secret).
std::string generateSecretBase32();

// RFC 6238 code (SHA-1, 6 digits) for a counter value.
std::string codeAtCounter(const std::string& secretBytes, int64_t counter);

// Returns the matched counter (checking ±1 step for clock skew) or -1.
int64_t verifyCounter(const std::string& secretBytes, const std::string& code,
                      int64_t nowSeconds);

// AES-256-GCM seal/open. Sealed format: v1:<nonce_hex>:<tag_hex>:<cipher_hex>.
// AAD binds the ciphertext to a subject (type:id:merchant), so a secret cannot
// be transplanted between users. openSecret throws on any tamper/mismatch.
std::string sealSecret(const std::string& base32Secret, const std::string& aad);
std::string openSecret(const std::string& sealed, const std::string& aad);

// Standard provisioning URI rendered by the BFF as a local QR code.
std::string otpauthUri(const std::string& base32Secret, const std::string& issuer,
                       const std::string& accountLabel);

}  // namespace magmapay::auth::totp
