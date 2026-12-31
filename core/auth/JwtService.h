#pragma once

#include <string>
#include "Identity.h"

namespace magmapay::auth {

struct Claims {
    std::string subjectId;
    std::string realm;        // "merchant" | "platform"
    std::string merchantId;   // merchant realm only
    std::string email;
    std::string role;
    bool mfa = false;
    int sessionVersion = 0;
};

struct IssuedToken {
    std::string token;
    int expiresInSeconds = 0;
};

// Minimal HS256 JWT (OpenSSL HMAC) — avoids an extra jwt library dependency.
// Config: custom_config.JwtBearer {JwtSecurityKey, JwtIssuer, JwtAudience,
// JwtExpirationTime(seconds)}. Missing/invalid key or issuer fails closed
// with ApiError 503 on issue; verification failures are ApiError 401.
IssuedToken issueToken(const IdentityCtx& identity, bool mfa);
Claims verifyToken(const std::string& token);

}  // namespace magmapay::auth
