#include "AuthService.h"
#include "../audit/AuditService.h"
#include "../db/TransactionUtil.h"
#include <optional>
#include "Crypto.h"
#include "PasswordHasher.h"
#include "TotpService.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <chrono>
#include <cctype>

namespace magmapay::auth {
namespace {

// Valid-format dummy hash so unknown accounts still pay a PBKDF2 round
// (blunts user-enumeration timing). The result is always discarded.
constexpr const char* kDummyHash =
    "pbkdf2_sha256$210000$000102030405060708090a0b0c0d0e0f$"
    "0000000000000000000000000000000000000000000000000000000000000000";

constexpr int kMaxRateAttempts = 10;

std::string normalizeEmail(std::string email) {
    std::string out;
    out.reserve(email.size());
    for (unsigned char c : email) {
        if (std::isspace(c)) continue;
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

std::string subjectTypeForRealm(const std::string& realm) {
    return realm == "platform" ? "platform_user" : "merchant_user";
}

std::string aadFor(const std::string& subjectType, const std::string& subjectId,
                   const std::string& merchantId) {
    return subjectType + ":" + subjectId + ":" +
           (merchantId.empty() ? std::string("platform") : merchantId);
}

ApiError invalidCredentials() {
    return ApiError::unauthorized("invalid_credentials",
                                  "Invalid email or password");
}

drogon::Task<bool> allowTotpAttempt(const std::string& subjectType,
                                    const std::string& subjectId,
                                    const std::string& purpose) {
    static constexpr const char* kRateSql = R"SQL(
INSERT INTO user_totp_rate_limit (subject_type, subject_id, purpose)
VALUES ($1, $2::uuid, $3)
ON CONFLICT (subject_type, subject_id, purpose) DO UPDATE SET
 attempts = CASE WHEN user_totp_rate_limit.window_start <= CURRENT_TIMESTAMP - INTERVAL '5 minutes'
                 THEN 1 ELSE LEAST(user_totp_rate_limit.attempts + 1, 100) END,
 window_start = CASE WHEN user_totp_rate_limit.window_start <= CURRENT_TIMESTAMP - INTERVAL '5 minutes'
                     THEN CURRENT_TIMESTAMP ELSE user_totp_rate_limit.window_start END,
 updated_at = CURRENT_TIMESTAMP
RETURNING attempts
)SQL";
    auto rows = co_await drogon::app().getDbClient()->execSqlCoro(
        kRateSql, subjectType, subjectId, purpose);
    co_return !rows.empty() && rows[0]["attempts"].as<int>() <= kMaxRateAttempts;
}

struct LoadedIdentity {
    IdentityCtx ctx;
    bool requireTotp = true;
};

// Loads the current identity by subject id (no credential material), or
// throws 401. Used after challenge completion and by AuthFilter resolution.
drogon::Task<LoadedIdentity> loadIdentity(const std::string& subjectType,
                                          const std::string& subjectId) {
    auto db = drogon::app().getDbClient();
    LoadedIdentity loaded;
    if (subjectType == "merchant_user") {
        auto rows = co_await db->execSqlCoro(
            "SELECT u.id::text AS id, u.merchant_id::text AS merchant_id, u.email,"
            " u.role, u.status, (u.totp_enrolled_at IS NOT NULL) AS totp_enrolled,"
            " u.session_version,"
            " m.merchant_code, m.status AS merchant_status, m.require_totp"
            " FROM merchant_user u JOIN merchant m ON m.id = u.merchant_id"
            " WHERE u.id = $1::uuid",
            subjectId);
        if (rows.empty() || fieldStr(rows[0]["status"]) != "active" ||
            fieldStr(rows[0]["merchant_status"]) != "active") {
            throw ApiError::unauthorized("unauthorized",
                                         "User or merchant is no longer authorized");
        }
        auto& ctx = loaded.ctx;
        ctx.realm = "merchant";
        ctx.subjectType = subjectType;
        ctx.subjectId = fieldStr(rows[0]["id"]);
        ctx.merchantId = fieldStr(rows[0]["merchant_id"]);
        ctx.merchantCode = fieldStr(rows[0]["merchant_code"]);
        ctx.email = fieldStr(rows[0]["email"]);
        ctx.role = fieldStr(rows[0]["role"]);
        ctx.totpEnrolled = rows[0]["totp_enrolled"].as<bool>();
        ctx.sessionVersion = rows[0]["session_version"].as<int>();
        loaded.requireTotp = rows[0]["require_totp"].as<bool>();
    } else if (subjectType == "platform_user") {
        auto rows = co_await db->execSqlCoro(
            "SELECT id::text AS id, email, role, status,"
            " (totp_enrolled_at IS NOT NULL) AS totp_enrolled,"
            " session_version"
            " FROM platform_user WHERE id = $1::uuid",
            subjectId);
        if (rows.empty() || fieldStr(rows[0]["status"]) != "active") {
            throw ApiError::unauthorized("unauthorized",
                                         "User is no longer authorized");
        }
        auto& ctx = loaded.ctx;
        ctx.realm = "platform";
        ctx.subjectType = subjectType;
        ctx.subjectId = fieldStr(rows[0]["id"]);
        ctx.email = fieldStr(rows[0]["email"]);
        ctx.role = fieldStr(rows[0]["role"]);
        ctx.totpEnrolled = rows[0]["totp_enrolled"].as<bool>();
        ctx.sessionVersion = rows[0]["session_version"].as<int>();
        loaded.requireTotp = true;  // platform users: always on
    } else {
        throw ApiError::unauthorized("unauthorized", "Unknown subject type");
    }
    co_return loaded;
}

}  // namespace

drogon::Task<LoginBeginResult> beginLogin(std::string realm,
                                          std::string merchantCode,
                                          std::string email,
                                          std::string password) {
    if (realm != "merchant" && realm != "platform") {
        throw ApiError::badRequest("invalid_realm",
                                   "realm must be 'merchant' or 'platform'");
    }
    email = normalizeEmail(email);
    if (email.empty() || password.empty()) throw invalidCredentials();
    if (realm == "merchant" && merchantCode.empty()) {
        throw ApiError::badRequest("merchant_code_required",
                                   "merchantCode is required for merchant login");
    }
    const std::string subjectType = subjectTypeForRealm(realm);
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
    try {
        std::optional<drogon::orm::Result> rowsOpt;
        if (realm == "merchant") {
            rowsOpt = co_await db->execSqlCoro(
                "SELECT u.id::text AS id, u.merchant_id::text AS merchant_id,"
                " u.email, u.password_hash, u.role, u.status,"
                " (u.totp_enrolled_at IS NOT NULL) AS totp_enrolled,"
                " u.session_version,"
                " m.merchant_code, m.status AS merchant_status, m.require_totp"
                " FROM merchant_user u JOIN merchant m ON m.id = u.merchant_id"
                " WHERE m.merchant_code = $1 AND u.email = $2",
                merchantCode, email);
        } else {
            rowsOpt = co_await db->execSqlCoro(
                "SELECT id::text AS id, email, password_hash, role, status,"
                " (totp_enrolled_at IS NOT NULL) AS totp_enrolled,"
                " session_version"
                " FROM platform_user WHERE email = $1",
                email);
        }
        const auto& rows = *rowsOpt;
        if (rows.empty()) {
            (void)verifyPassword(password, kDummyHash);  // timing equaliser
            throw invalidCredentials();
        }
        const std::string storedHash = fieldStr(rows[0]["password_hash"]);
        if (!verifyPassword(password, storedHash)) throw invalidCredentials();

        IdentityCtx identity;
        identity.realm = realm;
        identity.subjectType = subjectType;
        identity.subjectId = fieldStr(rows[0]["id"]);
        identity.email = fieldStr(rows[0]["email"]);
        identity.role = fieldStr(rows[0]["role"]);
        identity.totpEnrolled = rows[0]["totp_enrolled"].as<bool>();
        identity.sessionVersion = rows[0]["session_version"].as<int>();
        bool requireTotp = true;
        std::string merchantId;
        if (realm == "merchant") {
            if (fieldStr(rows[0]["status"]) != "active" ||
                fieldStr(rows[0]["merchant_status"]) != "active") {
                throw invalidCredentials();
            }
            merchantId = fieldStr(rows[0]["merchant_id"]);
            identity.merchantId = merchantId;
            identity.merchantCode = fieldStr(rows[0]["merchant_code"]);
            requireTotp = rows[0]["require_totp"].as<bool>();
        } else if (fieldStr(rows[0]["status"]) != "active") {
            throw invalidCredentials();
        }

        LoginBeginResult result;
        result.identity = identity;
        if (!requireTotp) {
            result.requiresTwoFactorAuth = false;
            result.hasToken = true;
            result.issued = issueToken(identity, /*mfa=*/false);
            co_return result;
        }

        // From here a JWT must never be issued before TOTP verification.
        // A missing/invalid TOTP_KEY fails closed via exception -> 503.
        (void)totp::encryptionKeyHex();
        if (!(co_await allowTotpAttempt(subjectType, identity.subjectId, "begin"))) {
            throw ApiError::tooMany("rate_limited",
                                    "Too many authentication attempts. Try again later.");
        }
        auto credRows = co_await db->execSqlCoro(
            "SELECT encrypted_secret FROM user_totp_credential"
            " WHERE subject_type = $1 AND subject_id = $2::uuid",
            subjectType, identity.subjectId);
        const bool enrolling = credRows.empty();
        const std::string aad = aadFor(subjectType, identity.subjectId, merchantId);
        std::string plainSecret;
        std::string encrypted;
        if (enrolling) {
            plainSecret = totp::generateSecretBase32();
            encrypted = totp::sealSecret(plainSecret, aad);
        } else {
            encrypted = fieldStr(credRows[0]["encrypted_secret"]);
        }
        const std::string token = crypto::randomHex(32);
        co_await db->execSqlCoro(
            "INSERT INTO user_totp_challenge (token_hash, subject_type, subject_id,"
            " merchant_id, encrypted_secret, enrolling, password_fingerprint)"
            " VALUES ($1, $2, $3::uuid,"
            " CASE WHEN $4 = '' THEN NULL ELSE $4::uuid END, $5, $6, $7)",
            crypto::sha256Hex(token), subjectType, identity.subjectId, merchantId,
            encrypted, enrolling, crypto::sha256Hex(storedHash));

        result.requiresTwoFactorAuth = true;
        result.challengeId = token;
        result.expiresInSeconds = 300;
        result.enrollmentRequired = enrolling;
        if (enrolling) {
            result.secret = plainSecret;  // shown once, never persisted in plaintext
            result.issuer = "MagmaPay";
            result.accountLabel =
                (realm == "merchant" ? identity.merchantCode : std::string("MagmaPay")) +
                "/" + email;
        }
        co_return result;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "beginLogin failed: " << e.what();
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
}

drogon::Task<LoginBeginResult> verifyTotp(std::string challengeId, std::string code) {
    const auto isHex64 = [](const std::string& s) {
        return s.size() == 64 &&
               s.find_first_not_of("0123456789abcdef") == std::string::npos;
    };
    if (!isHex64(challengeId)) {
        throw ApiError::unauthorized("invalid_totp",
                                     "Invalid or expired authentication code");
    }
    const std::string tokenHash = crypto::sha256Hex(challengeId);
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
    try {
        static constexpr const char* kAttemptSql = R"SQL(
UPDATE user_totp_challenge SET attempts = attempts + 1
WHERE token_hash = $1 AND consumed_at IS NULL
  AND expires_at > CURRENT_TIMESTAMP AND attempts < 5
RETURNING subject_type, subject_id::text AS subject_id,
          merchant_id::text AS merchant_id, encrypted_secret, enrolling
)SQL";
        auto rows = co_await db->execSqlCoro(kAttemptSql, tokenHash);
        if (rows.empty()) {
            throw ApiError::unauthorized("invalid_totp",
                                         "Invalid or expired authentication code");
        }
        const std::string subjectType = fieldStr(rows[0]["subject_type"]);
        const std::string subjectId = fieldStr(rows[0]["subject_id"]);
        const std::string merchantId = fieldStr(rows[0]["merchant_id"]);
        const std::string encrypted = fieldStr(rows[0]["encrypted_secret"]);
        if (!(co_await allowTotpAttempt(subjectType, subjectId, "verify"))) {
            throw ApiError::tooMany("rate_limited",
                                    "Too many authentication attempts. Try again later.");
        }
        const std::string secretBase32 =
            totp::openSecret(encrypted, aadFor(subjectType, subjectId, merchantId));
        std::string secretBytes;
        if (!totp::base32Decode(secretBase32, secretBytes)) {
            throw ApiError::unavailable("auth_unavailable",
                                        "Authentication service unavailable");
        }
        const int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                                   std::chrono::system_clock::now().time_since_epoch())
                                   .count();
        const int64_t matched = totp::verifyCounter(secretBytes, code, nowSec);
        if (matched < 0) {
            throw ApiError::unauthorized("invalid_totp",
                                         "Invalid authentication code");
        }
        // Atomically consume the challenge and persist/advance the credential.
        // Empty result = replay, race lost, policy/identity changed, or the
        // credential was reset since begin() — all deny the login.
        static constexpr const char* kCompleteSql = R"SQL(
WITH claimed AS (
  UPDATE user_totp_challenge c SET consumed_at = CURRENT_TIMESTAMP
  WHERE c.token_hash = $1 AND c.consumed_at IS NULL AND c.expires_at > CURRENT_TIMESTAMP
  AND (
    (c.subject_type = 'merchant_user' AND EXISTS (
      SELECT 1 FROM merchant_user u JOIN merchant m ON m.id = u.merchant_id
      WHERE u.id = c.subject_id AND u.merchant_id = c.merchant_id
        AND u.status = 'active' AND m.status = 'active' AND m.require_totp = true
        AND c.password_fingerprint = encode(sha256(convert_to(u.password_hash,'UTF8')),'hex')))
    OR
    (c.subject_type = 'platform_user' AND c.merchant_id IS NULL AND EXISTS (
      SELECT 1 FROM platform_user p
      WHERE p.id = c.subject_id AND p.status = 'active'
        AND c.password_fingerprint = encode(sha256(convert_to(p.password_hash,'UTF8')),'hex')))
  )
  RETURNING c.subject_type, c.subject_id, c.merchant_id, c.encrypted_secret, c.enrolling
)
INSERT INTO user_totp_credential AS existing
    (subject_type, subject_id, merchant_id, encrypted_secret, last_counter)
SELECT c.subject_type, c.subject_id, c.merchant_id, c.encrypted_secret, $2::bigint
FROM claimed c
WHERE c.enrolling OR EXISTS (
  SELECT 1 FROM user_totp_credential e
  WHERE e.subject_type = c.subject_type AND e.subject_id = c.subject_id)
ON CONFLICT (subject_type, subject_id)
DO UPDATE SET last_counter = EXCLUDED.last_counter, updated_at = CURRENT_TIMESTAMP
WHERE existing.encrypted_secret = EXCLUDED.encrypted_secret
  AND existing.merchant_id IS NOT DISTINCT FROM EXCLUDED.merchant_id
  AND existing.last_counter < EXCLUDED.last_counter
RETURNING subject_type, subject_id::text AS subject_id, merchant_id::text AS merchant_id
)SQL";
        rows = co_await db->execSqlCoro(kCompleteSql, tokenHash, matched);
        if (rows.empty()) {
            throw ApiError::unauthorized("invalid_totp",
                                         "Invalid or expired authentication code");
        }
        const std::string doneType = fieldStr(rows[0]["subject_type"]);
        const std::string doneId = fieldStr(rows[0]["subject_id"]);
        // Record enrollment time for profile display (best-effort).
        try {
            if (doneType == "merchant_user") {
                co_await db->execSqlCoro(
                    "UPDATE merchant_user SET totp_enrolled_at = COALESCE(totp_enrolled_at, now())"
                    " WHERE id = $1::uuid",
                    doneId);
            } else {
                co_await db->execSqlCoro(
                    "UPDATE platform_user SET totp_enrolled_at = COALESCE(totp_enrolled_at, now())"
                    " WHERE id = $1::uuid",
                    doneId);
            }
        } catch (const std::exception&) {
            // Non-critical bookkeeping; the credential row is authoritative.
        }
        const auto loaded = co_await loadIdentity(doneType, doneId);
        LoginBeginResult result;
        result.requiresTwoFactorAuth = true;
        result.identity = loaded.ctx;
        result.hasToken = true;
        result.issued = issueToken(loaded.ctx, /*mfa=*/true);
        co_return result;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "verifyTotp failed: " << e.what();
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
}

drogon::Task<IdentityCtx> resolveSubject(const Claims& claims) {
    const std::string subjectType = subjectTypeForRealm(claims.realm);
    auto loaded = co_await loadIdentity(subjectType, claims.subjectId);
    if (claims.sessionVersion != loaded.ctx.sessionVersion) {
        throw ApiError::unauthorized(
            "session_revoked",
            "Session has been revoked; please sign in again");
    }
    if (claims.realm == "merchant") {
        if (!claims.merchantId.empty() &&
            claims.merchantId != loaded.ctx.merchantId) {
            throw ApiError::unauthorized("unauthorized", "Token subject mismatch");
        }
        if (loaded.requireTotp && !claims.mfa) {
            throw ApiError::unauthorized(
                "mfa_required",
                "Two-factor authentication is required for this account");
        }
    } else if (!claims.mfa) {
        throw ApiError::unauthorized(
            "mfa_required",
            "Two-factor authentication is required for this account");
    }
    co_return loaded.ctx;
}

drogon::Task<void> cleanupExpiredTotp() {
    try {
        auto db = drogon::app().getDbClient();
        if (!db) co_return;
        co_await db->execSqlCoro(
            "DELETE FROM user_totp_challenge WHERE expires_at < CURRENT_TIMESTAMP");
        co_await db->execSqlCoro(
            "DELETE FROM user_totp_rate_limit"
            " WHERE window_start <= CURRENT_TIMESTAMP - INTERVAL '1 day'");
    } catch (const std::exception& e) {
        LOG_ERROR << "TOTP cleanup failed: " << e.what();
    }
}

drogon::Task<void> changePassword(const IdentityCtx& ctx,
                                  const std::string& currentPassword,
                                  const std::string& newPassword) {
    if (newPassword.size() < 8) {
        throw ApiError::badRequest(
            "weak_password", "New password must be at least 8 characters");
    }
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
    const std::string table =
        ctx.subjectType == "platform_user" ? "platform_user" : "merchant_user";
    auto rows = co_await db->execSqlCoro(
        "SELECT password_hash FROM " + table + " WHERE id = $1::uuid",
        ctx.subjectId);
    if (rows.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
    const std::string storedHash = fieldStr(rows[0]["password_hash"]);
    if (!verifyPassword(currentPassword, storedHash)) {
        throw ApiError::unauthorized("invalid_credentials",
                                     "Current password is incorrect");
    }
    const std::string newHash = hashPassword(newPassword);
    auto updated = co_await db->execSqlCoro(
        "UPDATE " + table +
        " SET password_hash = $1, session_version = session_version + 1"
        " WHERE id = $2::uuid",
        newHash, ctx.subjectId);
    if (updated.affectedRows() != 1) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Password could not be changed");
    }
    {
        audit::AuditRecord rec = audit::forIdentity(
            ctx, "auth.password.change", ctx.subjectType, ctx.subjectId);
        co_await audit::record(db, rec);
    }
}

drogon::Task<Json::Value> adminResetTotp(const IdentityCtx& ctx,
                                         const std::string& subjectType,
                                         const std::string& subjectId,
                                         const std::string& ipAddress) {
    if (!ctx.isPlatform() ||
        !(ctx.role == "super_admin" || ctx.role == "operator")) {
        throw ApiError::forbidden("forbidden",
                                  "Platform super_admin or operator required");
    }
    if (subjectType != "merchant_user" && subjectType != "platform_user") {
        throw ApiError::badRequest(
            "invalid_subject_type",
            "subjectType must be merchant_user or platform_user");
    }
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
    auto tx = co_await db->newTransactionCoro();
    const std::string table =
        subjectType == "platform_user" ? "platform_user" : "merchant_user";
    auto users = co_await tx->execSqlCoro(
        "SELECT id::text AS id, email FROM " + table +
            " WHERE id = $1::uuid FOR UPDATE",
        subjectId);
    if (users.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("subject_not_found", "User not found");
    }
    co_await tx->execSqlCoro(
        "DELETE FROM user_totp_credential"
        " WHERE subject_type = $1 AND subject_id = $2::uuid",
        subjectType, subjectId);
    co_await tx->execSqlCoro(
        "DELETE FROM user_totp_challenge"
        " WHERE subject_type = $1 AND subject_id = $2::uuid",
        subjectType, subjectId);
    co_await tx->execSqlCoro(
        "UPDATE " + table +
        " SET totp_enrolled_at = NULL,"
        " session_version = session_version + 1, updated_at = now()"
        " WHERE id = $1::uuid",
        subjectId);

    Json::Value out;
    out["subjectType"] = subjectType;
    out["subjectId"] = subjectId;
    out["reset"] = true;

    audit::AuditRecord rec = audit::forIdentity(
        ctx, "auth.totp.admin_reset", subjectType, subjectId);
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["subjectType"] = subjectType;
    after["totpEnrolled"] = false;
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
    co_return out;
}

}  // namespace magmapay::auth
