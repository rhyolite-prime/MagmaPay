#pragma once

#include <drogon/utils/coroutine.h>
#include <string>
#include "Identity.h"
#include "JwtService.h"

namespace magmapay::auth {

struct LoginBeginResult {
    bool requiresTwoFactorAuth = false;
    // Challenge state (no token yet):
    std::string challengeId;
    int expiresInSeconds = 0;
    bool enrollmentRequired = false;
    std::string secret;        // base32, enrollment only, shown once
    std::string issuer;        // enrollment only
    std::string accountLabel;  // enrollment only
    // Token state (2FA not required by policy):
    bool hasToken = false;
    IssuedToken issued;
    IdentityCtx identity;
};

// Password login (Phase 1, Spec §12.1.1). `realm` is "merchant" (requires
// merchantCode) or "platform". When TOTP is required this returns a
// challenge and NEVER a JWT; enrollment secrets are returned only on first
// enrollment. Throws ApiError (401 generic / 429 rate-limited / 503 config).
drogon::Task<LoginBeginResult> beginLogin(std::string realm,
                                          std::string merchantCode,
                                          std::string email,
                                          std::string password);

// Verifies a 6-digit TOTP code against a pending challenge and, on success
// only, issues the session JWT (mfa:true).
drogon::Task<LoginBeginResult> verifyTotp(std::string challengeId, std::string code);

// Re-resolves the current identity for a verified JWT (used by AuthFilter):
// checks the subject is still active (and merchant active), and enforces the
// mfa claim whenever policy requires TOTP. Throws ApiError 401/503.
drogon::Task<IdentityCtx> resolveSubject(const Claims& claims);

// Deletes expired TOTP challenges and stale rate-limit windows (daily job).
drogon::Task<void> cleanupExpiredTotp();

// Operator-assisted lost-device recovery (Phase 8, §12.1.1): platform
// super_admin/operator only (controller also step-up-verifies the
// operator). In ONE transaction: deletes the subject's TOTP credential,
// invalidates all pending challenges, clears enrollment and bumps the
// session version (existing JWTs die). The next login re-enrolls. The
// saved secret is never revealed. Audited as auth.totp.admin_reset.
drogon::Task<Json::Value> adminResetTotp(const IdentityCtx& ctx,
                                         const std::string& subjectType,
                                         const std::string& subjectId,
                                         const std::string& ipAddress);

// Changes the authenticated subject's own password (Phase 5 settings UI).
// Verifies the current password first; throws ApiError 401 on mismatch.
drogon::Task<void> changePassword(const IdentityCtx& ctx,
                                  const std::string& currentPassword,
                                  const std::string& newPassword);

}  // namespace magmapay::auth
