#include "ApiKeyService.h"
#include "../audit/AuditService.h"
#include "../db/TransactionUtil.h"
#include "../compliance/KycPolicy.h"
#include "../http/ServiceError.h"
#include "Crypto.h"
#include "TotpService.h"
#include <drogon/drogon.h>
#include <algorithm>
#include <ctime>
#include <set>

namespace magmapay::auth {
namespace {

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
    return db;
}

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

std::string optStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() &&
           s.compare(0, prefix.size(), prefix) == 0;
}

const std::set<std::string>& scopeVocabSet() {
    static const std::set<std::string> kScopes = {
        "read:transactions", "read:payments",  "read:payouts",
        "read:balance",      "read:dashboard", "read:statements",
        "read:settlements",  "read:beneficiaries", "read:gateways",
        "read:webhooks",     "read:audit",     "read:reports",
        "erp:export",        "erp:read",
        "write:payments",    "write:payouts",  "write:transfers",
        "write:beneficiaries", "manage:webhooks", "erp:manage",
    };
    return kScopes;
}

std::string aadForSubject(const std::string& subjectType,
                          const std::string& subjectId,
                          const std::string& merchantId) {
    // Must match AuthService::aadFor exactly.
    return subjectType + ":" + subjectId + ":" +
           (merchantId.empty() ? std::string("platform") : merchantId);
}

std::string merchantScopeOf(const IdentityCtx& ctx,
                            const std::string& overrideId) {
    if (ctx.isMerchant()) {
        if (!overrideId.empty() && overrideId != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden", "Merchants can only manage their own API keys");
        }
        return ctx.merchantId;
    }
    return overrideId;
}

void requireKeyManager(const IdentityCtx& ctx) {
    // Key lifecycle is a portal (JWT) action: merchant admins (and platform
    // operators for any merchant) manage keys. API-key actors never reach
    // here (denied in RbacFilter), but fail closed regardless.
    if (ctx.isApiKey()) {
        throw ApiError::forbidden(
            "forbidden", "API keys cannot manage API keys");
    }
    if (ctx.isPlatform()) {
        if (ctx.role == "super_admin" || ctx.role == "operator") return;
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    if (ctx.role != "admin") {
        throw ApiError::forbidden(
            "forbidden", "Only merchant admins can manage API keys");
    }
}

struct MintedToken {
    std::string token;
    std::string lookup;
    std::string hash;
    std::string prefix;  // display prefix (first 14 chars of token)
    std::string last4;
};

MintedToken mintToken(const std::string& kind, const std::string& env) {
    std::string prefix;
    if (kind == "publishable") {
        prefix = env == "live" ? "pk_live_" : "pk_test_";
    } else {
        prefix = env == "live" ? "mp_live_" : "mp_test_";
    }
    MintedToken out;
    out.lookup = crypto::randomHex(6);    // 12 hex chars
    const std::string secret = crypto::randomHex(24);  // 48 hex chars
    out.token = prefix + out.lookup + "_" + secret;
    out.hash = crypto::sha256Hex(out.token);
    out.prefix = out.token.substr(0, 14);
    out.last4 = out.token.substr(out.token.size() - 4);
    return out;
}

Json::Value keyToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["name"] = fieldStr(row["name"]);
    j["kind"] = fieldStr(row["kind"]);
    j["environment"] = fieldStr(row["environment"]);
    j["keyPrefix"] = fieldStr(row["key_prefix"]);
    j["keyLast4"] = fieldStr(row["key_last4"]);
    Json::Value scopes(Json::arrayValue);
    for (const auto& sc : parseApiKeyScopes(fieldStr(row["scopes"]))) {
        scopes.append(sc);
    }
    j["scopes"] = scopes;
    j["rateLimitPerMinute"] = row["rate_limit_per_minute"].as<int>();
    j["expiresAt"] = row["expires_at"].isNull()
                         ? Json::nullValue
                         : Json::Value(fieldStr(row["expires_at"]));
    j["revokedAt"] = row["revoked_at"].isNull()
                         ? Json::nullValue
                         : Json::Value(fieldStr(row["revoked_at"]));
    j["status"] = !row["revoked_at"].isNull() ? "revoked" : "active";
    j["lastUsedAt"] = row["last_used_at"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["last_used_at"]));
    j["createdAt"] = fieldStr(row["created_at"]);
    return j;
}

const char* kKeyCols =
    "id::text AS id, merchant_id::text AS merchant_id, name, kind,"
    " environment, key_prefix, key_last4, scopes, rate_limit_per_minute,"
    " expires_at::text AS expires_at, revoked_at::text AS revoked_at,"
    " last_used_at::text AS last_used_at, created_at::text AS created_at";

void validateScopes(const std::vector<std::string>& scopes,
                    const std::string& kind) {
    for (const auto& sc : scopes) {
        if (sc == "*") {
            if (kind == "publishable") {
                throw ApiError::badRequest(
                    "invalid_scope",
                    "Publishable keys cannot hold the wildcard scope");
            }
            continue;
        }
        if (!validApiKeyScope(sc)) {
            throw ApiError::badRequest("invalid_scope",
                                       "Unknown scope: " + sc);
        }
        if (kind == "publishable" &&
            sc.compare(0, 5, "write") == 0) {
            throw ApiError::badRequest(
                "invalid_scope",
                "Publishable keys are read-only; scope not allowed: " + sc);
        }
        if (kind == "publishable" &&
            (sc == "manage:webhooks" || sc == "erp:manage")) {
            throw ApiError::badRequest(
                "invalid_scope",
                "Publishable keys are read-only; scope not allowed: " + sc);
        }
    }
}

}  // namespace

// --- pure helpers -----------------------------------------------------------

bool parseApiKeyToken(const std::string& token, ParsedApiKeyToken& out) {
    struct Prefix {
        const char* text;
        const char* kind;
        const char* env;
    };
    static const Prefix kPrefixes[] = {
        {"mp_live_", "secret", "live"},
        {"mp_test_", "secret", "sandbox"},
        {"pk_live_", "publishable", "live"},
        {"pk_test_", "publishable", "sandbox"},
    };
    for (const auto& p : kPrefixes) {
        const std::string prefix = p.text;
        if (!startsWith(token, prefix)) continue;
        const std::string rest = token.substr(prefix.size());
        const std::size_t split = rest.find('_');
        if (split == std::string::npos) return false;
        const std::string lookup = rest.substr(0, split);
        const std::string secret = rest.substr(split + 1);
        if (lookup.size() != 12 || secret.size() < 32) return false;
        const auto hexOnly = [](const std::string& v) {
            return std::all_of(v.begin(), v.end(), [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
            });
        };
        if (!hexOnly(lookup) || !hexOnly(secret)) return false;
        out.kind = p.kind;
        out.environment = p.env;
        out.lookup = lookup;
        return true;
    }
    return false;
}

std::string hashApiKeyToken(const std::string& token) {
    return crypto::sha256Hex(token);
}

const std::vector<std::string>& apiKeyScopeVocabulary() {
    static const std::vector<std::string> kVocab = {
        "read:transactions", "read:payments",  "read:payouts",
        "read:balance",      "read:dashboard", "read:statements",
        "read:settlements",  "read:beneficiaries", "read:gateways",
        "read:webhooks",     "read:audit",     "read:reports",
        "erp:export",        "erp:read",
        "write:payments",    "write:payouts",  "write:transfers",
        "write:beneficiaries", "manage:webhooks", "erp:manage",
    };
    return kVocab;
}

bool validApiKeyScope(const std::string& scope) {
    return scopeVocabSet().count(scope) > 0;
}

std::vector<std::string> parseApiKeyScopes(const std::string& csv) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos < csv.size()) {
        const std::size_t comma = csv.find(',', pos);
        const std::string one = csv.substr(
            pos, comma == std::string::npos ? std::string::npos : comma - pos);
        if (!one.empty()) out.push_back(one);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

std::string joinApiKeyScopes(const std::vector<std::string>& scopes) {
    std::string out;
    for (const auto& sc : scopes) {
        if (!out.empty()) out += ",";
        out += sc;
    }
    return out;
}

bool apiKeyScopeAllows(const std::vector<std::string>& granted,
                       const std::string& required) {
    for (const auto& g : granted) {
        if (g == "*" || g == required) return true;
    }
    return false;
}

// --- step-up TOTP ------------------------------------------------------------

drogon::Task<void> verifyStepUpTotp(const IdentityCtx& ctx,
                                   const std::string& code) {
    if (!ctx.totpEnrolled) co_return;
    if (code.empty()) {
        throw ApiError::forbidden(
            "totp_required",
            "Enter your authenticator code to confirm this action");
    }
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        "SELECT encrypted_secret FROM user_totp_credential"
        " WHERE subject_type = $1 AND subject_id = $2::uuid",
        ctx.subjectType, ctx.subjectId);
    if (rows.empty()) {
        throw ApiError::forbidden("totp_required",
                                  "Two-factor authentication is not set up");
    }
    std::string secretBytes;
    try {
        const std::string aad = aadForSubject(ctx.subjectType, ctx.subjectId,
                                              ctx.merchantId);
        const std::string secretBase32 =
            totp::openSecret(fieldStr(rows[0]["encrypted_secret"]), aad);
        if (!totp::base32Decode(secretBase32, secretBytes)) {
            throw ApiError::unavailable("auth_unavailable",
                                        "Two-factor verification unavailable");
        }
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception&) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Two-factor verification unavailable");
    }
    const int64_t matched = totp::verifyCounter(
        secretBytes, code, static_cast<int64_t>(std::time(nullptr)));
    if (matched < 0) {
        throw ApiError::forbidden("invalid_totp",
                                  "Authenticator code is incorrect");
    }
}

// --- lifecycle ----------------------------------------------------------------

drogon::Task<Json::Value> createApiKey(const IdentityCtx& ctx,
                                       CreateApiKeyInput input,
                                       const std::string& ipAddress) {
    requireKeyManager(ctx);
    const std::string merchantId = merchantScopeOf(ctx, input.merchantId);
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required");
    }
    if (input.name.empty() || input.name.size() > 80) {
        throw ApiError::badRequest("invalid_name",
                                   "A key name (max 80 chars) is required");
    }
    if (input.kind != "secret" && input.kind != "publishable") {
        throw ApiError::badRequest("invalid_kind",
                                   "kind must be secret or publishable");
    }
    if (input.environment != "live" && input.environment != "sandbox") {
        throw ApiError::badRequest("invalid_environment",
                                   "environment must be live or sandbox");
    }
    if (!input.expiresAt.empty()) {
        auto db0 = requireDb();
        auto exp = co_await db0->execSqlCoro(
            "SELECT ($1::timestamptz > now()) AS future", input.expiresAt);
        if (exp.empty() || !exp[0]["future"].as<bool>()) {
            throw ApiError::badRequest("invalid_expiry",
                                       "expiresAt must be in the future");
        }
    }
    if (input.rateLimitPerMinute < 1 || input.rateLimitPerMinute > 100000) {
        throw ApiError::badRequest("invalid_rate_limit",
                                   "rateLimitPerMinute must be 1..100000");
    }
    std::vector<std::string> scopes = input.scopes;
    std::sort(scopes.begin(), scopes.end());
    scopes.erase(std::unique(scopes.begin(), scopes.end()), scopes.end());
    validateScopes(scopes, input.kind);
    const std::string scopesCsv = joinApiKeyScopes(scopes);

    auto db = requireDb();
    auto merchant = co_await db->execSqlCoro(
        "SELECT id::text AS id FROM merchant WHERE id = $1::uuid",
        merchantId);
    if (merchant.empty()) {
        throw ApiError::notFound("merchant_not_found", "Merchant not found");
    }
    const std::string insertSql =
        "INSERT INTO merchant_api_key (merchant_id, name, kind,"
        " environment, key_lookup, key_hash, key_prefix, key_last4,"
        " scopes, rate_limit_per_minute, expires_at, created_by_type,"
        " created_by_id)"
        " VALUES ($1::uuid, $2, $3, $4, $5, $6, $7, $8, $9, $10,"
        " CASE WHEN $11 = '' THEN NULL ELSE $11::timestamptz END,"
        " $12, $13::uuid) RETURNING " +
        std::string(kKeyCols);

    auto tx = co_await db->newTransactionCoro();
    int64_t attempts = 0;
    std::string keyId;
    Json::Value created;
    MintedToken minted;
    bool inserted = false;
    while (!inserted && attempts < 3) {
        ++attempts;
        minted = mintToken(input.kind, input.environment);
        try {
            auto rows = co_await tx->execSqlCoro(
                insertSql,
                merchantId, input.name, input.kind, input.environment,
                minted.lookup, minted.hash, minted.prefix, minted.last4,
                scopesCsv, static_cast<int32_t>(input.rateLimitPerMinute),
                input.expiresAt, ctx.subjectType, ctx.subjectId);
            if (!rows.empty()) {
                created = keyToJson(rows[0]);
                keyId = fieldStr(rows[0]["id"]);
                inserted = true;
            }
        } catch (const std::exception&) {
            // Lookup collision (astronomically unlikely): abandon this tx
            // attempt and retry with a fresh token in a new transaction.
            if (attempts >= 3) throw;
        }
        if (!inserted) {
            if (tx) tx->rollback();
            tx = co_await db->newTransactionCoro();
        }
    }
    if (!inserted) {
        throw ApiError::unavailable("auth_unavailable",
                                    "API key could not be created");
    }
    audit::AuditRecord rec = audit::forIdentity(ctx, "api_key.create",
                                                "merchant_api_key", keyId);
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["name"] = input.name;
    after["kind"] = input.kind;
    after["environment"] = input.environment;
    after["keyPrefix"] = minted.prefix;
    after["keyLast4"] = minted.last4;
    Json::Value scopeArr(Json::arrayValue);
    for (const auto& sc : scopes) scopeArr.append(sc);
    after["scopes"] = scopeArr;
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("auth_unavailable",
                                    "API key could not be created");
    }
    created["secret"] = minted.token;
    co_return created;
}

drogon::Task<Json::Value> listApiKeys(const IdentityCtx& ctx,
                                      const std::string& merchantIdOverride) {
    if (ctx.isApiKey()) {
        throw ApiError::forbidden("forbidden",
                                  "API keys cannot manage API keys");
    }
    const std::string merchantId = merchantScopeOf(ctx, merchantIdOverride);
    auto db = requireDb();
    const std::string listSql =
        std::string("SELECT ") + kKeyCols +
        " FROM merchant_api_key"
        " WHERE ($1 = '' OR merchant_id = $1::uuid)"
        " ORDER BY created_at DESC LIMIT 200";
    auto rows = co_await db->execSqlCoro(listSql, merchantId);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(keyToJson(row));
    co_return out;
}

drogon::Task<void> revokeApiKey(const IdentityCtx& ctx,
                                const std::string& keyId,
                                const std::string& ipAddress) {
    requireKeyManager(ctx);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kKeyCols +
        " FROM merchant_api_key WHERE id = $1::uuid FOR UPDATE";
    auto rows = co_await tx->execSqlCoro(selectSql, keyId);
    if (rows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("api_key_not_found", "API key not found");
    }
    const Json::Value before = keyToJson(rows[0]);
    const std::string ownerMerchant = fieldStr(rows[0]["merchant_id"]);
    if (ctx.isMerchant() && ctx.merchantId != ownerMerchant) {
        if (tx) tx->rollback();
        throw ApiError::forbidden("forbidden",
                                  "Merchants can only manage their own keys");
    }
    co_await tx->execSqlCoro(
        "UPDATE merchant_api_key SET revoked_at = now(), updated_at = now()"
        " WHERE id = $1::uuid AND revoked_at IS NULL",
        keyId);
    audit::AuditRecord rec = audit::forIdentity(ctx, "api_key.revoke",
                                                "merchant_api_key", keyId);
    rec.merchantId = ownerMerchant;
    rec.ipAddress = ipAddress;
    rec.beforeState = before;
    Json::Value after = before;
    after["status"] = "revoked";
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("auth_unavailable",
                                    "API key could not be revoked");
    }
}

drogon::Task<Json::Value> rotateApiKey(const IdentityCtx& ctx,
                                       const std::string& keyId,
                                       const std::string& ipAddress) {
    requireKeyManager(ctx);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kKeyCols +
        " FROM merchant_api_key WHERE id = $1::uuid FOR UPDATE";
    auto rows = co_await tx->execSqlCoro(selectSql, keyId);
    if (rows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("api_key_not_found", "API key not found");
    }
    const Json::Value before = keyToJson(rows[0]);
    const std::string ownerMerchant = fieldStr(rows[0]["merchant_id"]);
    if (ctx.isMerchant() && ctx.merchantId != ownerMerchant) {
        if (tx) tx->rollback();
        throw ApiError::forbidden("forbidden",
                                  "Merchants can only manage their own keys");
    }
    if (!rows[0]["revoked_at"].isNull()) {
        if (tx) tx->rollback();
        throw ApiError::conflict("api_key_revoked",
                                 "A revoked key cannot be rotated");
    }
    const MintedToken minted =
        mintToken(fieldStr(rows[0]["kind"]), fieldStr(rows[0]["environment"]));
    const std::string updateSql =
        "UPDATE merchant_api_key SET key_lookup = $1,"
        " key_hash = $2, key_prefix = $3, key_last4 = $4,"
        " revoked_at = NULL, updated_at = now()"
        " WHERE id = $5::uuid RETURNING " +
        std::string(kKeyCols);
    auto updated = co_await tx->execSqlCoro(
        updateSql, minted.lookup, minted.hash, minted.prefix, minted.last4,
        keyId);
    Json::Value out = keyToJson(updated[0]);
    audit::AuditRecord rec = audit::forIdentity(ctx, "api_key.rotate",
                                                "merchant_api_key", keyId);
    rec.merchantId = ownerMerchant;
    rec.ipAddress = ipAddress;
    rec.beforeState = before;
    Json::Value after = out;
    after.removeMember("secret");
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("auth_unavailable",
                                    "API key could not be rotated");
    }
    out["secret"] = minted.token;
    co_return out;
}

// --- authentication ------------------------------------------------------------

drogon::Task<IdentityCtx> authenticateApiKey(const std::string& token) {
    ParsedApiKeyToken parsed;
    if (!parseApiKeyToken(token, parsed)) {
        throw ApiError::unauthorized("invalid_api_key", "Invalid API key");
    }
    auto db = requireDb();
    const std::string presentedHash = hashApiKeyToken(token);
    auto rows = co_await db->execSqlCoro(
        "SELECT k.id::text AS id, k.merchant_id::text AS merchant_id,"
        " k.kind, k.environment, k.scopes, k.rate_limit_per_minute,"
        " k.key_hash, k.revoked_at::text AS revoked_at,"
        " k.expires_at::text AS expires_at, m.merchant_code,"
        " m.status AS merchant_status, m.kyc_status"
        " FROM merchant_api_key k JOIN merchant m ON m.id = k.merchant_id"
        " WHERE k.key_lookup = $1",
        parsed.lookup);
    if (rows.empty() ||
        !crypto::constantTimeEquals(presentedHash,
                                    fieldStr(rows[0]["key_hash"]))) {
        throw ApiError::unauthorized("invalid_api_key", "Invalid API key");
    }
    if (!rows[0]["revoked_at"].isNull()) {
        throw ApiError::unauthorized("api_key_revoked", "API key has been revoked");
    }
    if (!rows[0]["expires_at"].isNull()) {
        auto expired = co_await db->execSqlCoro(
            "SELECT ($1::timestamptz <= now()) AS expired",
            fieldStr(rows[0]["expires_at"]));
        if (!expired.empty() && expired[0]["expired"].as<bool>()) {
            throw ApiError::unauthorized("api_key_expired", "API key has expired");
        }
    }
    const std::string merchantStatus = fieldStr(rows[0]["merchant_status"]);
    if (merchantStatus != "active") {
        throw ApiError::unauthorized(
            "merchant_not_active",
            "Merchant account is not active");
    }
    if (compliance::kycBlocksTransactions(fieldStr(rows[0]["kyc_status"]))) {
        throw ApiError::forbidden(
            "kyc_not_approved",
            "Merchant KYC is " + fieldStr(rows[0]["kyc_status"]) +
                "; API keys are unusable");
    }
    IdentityCtx ctx;
    ctx.realm = "merchant";
    ctx.subjectType = "api_key";
    ctx.subjectId = fieldStr(rows[0]["id"]);
    ctx.merchantId = fieldStr(rows[0]["merchant_id"]);
    ctx.merchantCode = fieldStr(rows[0]["merchant_code"]);
    ctx.role = "api_key";
    ctx.totpEnrolled = false;
    ctx.authMethod = "api_key";
    ctx.apiKeyId = fieldStr(rows[0]["id"]);
    ctx.apiKeyScopes = parseApiKeyScopes(fieldStr(rows[0]["scopes"]));
    ctx.apiKeyEnvironment = fieldStr(rows[0]["environment"]);
    ctx.apiKeyPublishable = fieldStr(rows[0]["kind"]) == "publishable";
    ctx.apiKeyRateLimitPerMinute =
        rows[0]["rate_limit_per_minute"].as<int64_t>();
    co_return ctx;
}

drogon::Task<void> recordApiKeyUsage(const std::string& keyId,
                                     const std::string& merchantId,
                                     const std::string& method,
                                     const std::string& path,
                                     const std::string& ipAddress,
                                     const std::string& userAgent) {
    try {
        auto db = drogon::app().getDbClient();
        if (!db) co_return;
        co_await db->execSqlCoro(
            "INSERT INTO api_key_usage (api_key_id, merchant_id, method,"
            " path, ip_address, user_agent) VALUES ($1::uuid, $2::uuid,"
            " $3, $4, $5, $6)",
            keyId, merchantId, method, path, ipAddress, userAgent);
        co_await db->execSqlCoro(
            "UPDATE merchant_api_key SET last_used_at = now(),"
            " last_used_ip = $1, updated_at = now() WHERE id = $2::uuid",
            ipAddress, keyId);
    } catch (const std::exception& e) {
        LOG_WARN << "api key usage logging failed: " << e.what();
    }
}

ApiKeyRateLimiter& ApiKeyRateLimiter::instance() {
    static ApiKeyRateLimiter limiter;
    return limiter;
}

bool ApiKeyRateLimiter::allow(const std::string& keyId,
                              const std::string& merchantId,
                              int64_t perMinuteLimit) {
    constexpr int64_t kMerchantCapPerMinute = 3000;
    const auto now = std::chrono::steady_clock::now();
    const auto cutoff = now - std::chrono::seconds(60);
    std::lock_guard<std::mutex> lock(mutex_);
    const auto admit = [&](const std::string& bucket, int64_t limit) {
        auto& window = windows_[bucket];
        while (!window.empty() && window.front() <= cutoff) {
            window.pop_front();
        }
        if (static_cast<int64_t>(window.size()) >= limit) return false;
        window.push_back(now);
        return true;
    };
    if (!admit("key:" + keyId, perMinuteLimit)) return false;
    if (!admit("merchant:" + merchantId, kMerchantCapPerMinute)) return false;
    return true;
}

void ApiKeyRateLimiter::resetForTests() {
    std::lock_guard<std::mutex> lock(mutex_);
    windows_.clear();
}

}  // namespace magmapay::auth
