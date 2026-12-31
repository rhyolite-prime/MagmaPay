#pragma once

#include "Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <deque>
#include <chrono>

namespace magmapay::auth {

// FR-8 merchant API keys (Phase 7).
//
// Token format: <prefix><lookup>_<secret>
//   prefix  mp_live_ | mp_test_   (secret keys, environments live/sandbox)
//           pk_live_ | pk_test_   (publishable keys — read-only by policy)
//   lookup  12 hex chars, stored in plaintext (public identifier)
//   secret  48 hex chars; only SHA-256(full token) is stored.
// The full token is returned exactly once at creation/rotation; the API
// only ever shows prefix + last-4 afterwards (FR-8.2).

struct ParsedApiKeyToken {
    std::string kind;         // "secret" | "publishable"
    std::string environment;  // "live" | "sandbox"
    std::string lookup;       // public id segment
};

bool parseApiKeyToken(const std::string& token, ParsedApiKeyToken& out);
std::string hashApiKeyToken(const std::string& token);

const std::vector<std::string>& apiKeyScopeVocabulary();
bool validApiKeyScope(const std::string& scope);
std::vector<std::string> parseApiKeyScopes(const std::string& csv);
std::string joinApiKeyScopes(const std::vector<std::string>& scopes);
bool apiKeyScopeAllows(const std::vector<std::string>& granted,
                       const std::string& required);

struct CreateApiKeyInput {
    std::string merchantId;  // resolved/scoped by the service
    std::string name;
    std::string kind = "secret";
    std::string environment = "sandbox";
    std::vector<std::string> scopes;
    int rateLimitPerMinute = 600;
    std::string expiresAt;  // ISO timestamp; empty = never
};

// --- lifecycle (portal JWT or platform actors; API-key actors are denied
// in RbacFilter before they can reach these) ------------------------------

// Sensitive-action step-up (Spec §12.1): when the acting user has TOTP
// enrolled, `code` must be a valid current TOTP code. No-op when the user
// has no enrolled credential. Throws ApiError 403 otherwise.
drogon::Task<void> verifyStepUpTotp(const IdentityCtx& ctx,
                                   const std::string& code);

// Creates a key; returns the key JSON including the one-time `secret`.
drogon::Task<Json::Value> createApiKey(const IdentityCtx& ctx,
                                       CreateApiKeyInput input,
                                       const std::string& ipAddress);
drogon::Task<Json::Value> listApiKeys(const IdentityCtx& ctx,
                                      const std::string& merchantIdOverride);
drogon::Task<void> revokeApiKey(const IdentityCtx& ctx,
                                const std::string& keyId,
                                const std::string& ipAddress);
// Mints a replacement token for the same key row (lookup changes, so the
// old token stops working immediately); returns JSON incl. new `secret`.
drogon::Task<Json::Value> rotateApiKey(const IdentityCtx& ctx,
                                       const std::string& keyId,
                                       const std::string& ipAddress);

// --- authentication path (AuthFilter) --------------------------------------

// Resolves a presented token to a merchant IdentityCtx (authMethod
// "api_key"). Throws ApiError 401 (invalid_api_key / api_key_revoked /
// api_key_expired / merchant_suspended) on any failure.
drogon::Task<IdentityCtx> authenticateApiKey(const std::string& token);

// Best-effort usage logging + last-used stamps (FR-8.4). Never throws.
drogon::Task<void> recordApiKeyUsage(const std::string& keyId,
                                     const std::string& merchantId,
                                     const std::string& method,
                                     const std::string& path,
                                     const std::string& ipAddress,
                                     const std::string& userAgent);

// In-process fixed-window rate limiter (FR-8.5, per-key + per-merchant).
// v1 keeps counters in memory (single API tier); Redis-backed buckets are a
// Phase 8 hardening item. Returns false when the request must be denied.
class ApiKeyRateLimiter {
public:
    static ApiKeyRateLimiter& instance();
    bool allow(const std::string& keyId, const std::string& merchantId,
               int64_t perMinuteLimit);
    void resetForTests();

private:
    std::mutex mutex_;
    std::unordered_map<std::string,
                       std::deque<std::chrono::steady_clock::time_point>>
        windows_;
};

}  // namespace magmapay::auth
