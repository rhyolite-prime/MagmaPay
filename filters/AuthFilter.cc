#include "AuthFilter.h"
#include "../core/auth/ApiKeyService.h"
#include "../core/auth/AuthService.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include <drogon/drogon.h>

namespace magmapay {
namespace {

void deny(const drogon::FilterCallback& callback, const ApiError& err) {
    callback(api::errorResponse(err));
}

std::string cookieValue(const drogon::HttpRequestPtr& req,
                        const std::string& name) {
    const std::string header = req->getHeader("Cookie");
    std::size_t pos = 0;
    while (pos < header.size()) {
        const auto semi = header.find(';', pos);
        const std::string pair = header.substr(
            pos, semi == std::string::npos ? std::string::npos : semi - pos);
        const auto eq = pair.find('=');
        if (eq != std::string::npos) {
            std::string key = pair.substr(0, eq);
            while (!key.empty() && key.back() == ' ') key.pop_back();
            while (!key.empty() && key.front() == ' ') key.erase(key.begin());
            if (key == name) return pair.substr(eq + 1);
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    return {};
}

std::string bearerToken(const drogon::HttpRequestPtr& req) {
    auto header = req->getHeader("Authorization");
    if (header.empty()) header = req->getHeader("authorization");
    if (header.compare(0, 7, "Bearer ") == 0 && header.size() > 7) {
        return header.substr(7);
    }
    // BFF-held session cookie (Phase 5 portal): same JWT, cookie transport.
    return cookieValue(req, "mp_session");
}

// Phase 7: merchant API keys may be presented as Bearer tokens
// (mp_live_/mp_test_/pk_live_/pk_test_) or dedicated headers.
std::string presentedApiKey(const drogon::HttpRequestPtr& req,
                            const std::string& bearer) {
    for (const char* name :
         {"X-Api-Key", "x-api-key", "X-MagmaPay-Api-Key", "x-magmapay-api-key"}) {
        const std::string value = req->getHeader(name);
        if (!value.empty()) return value;
    }
    auth::ParsedApiKeyToken parsed;
    if (!bearer.empty() && auth::parseApiKeyToken(bearer, parsed)) {
        return bearer;
    }
    return {};
}

void setIdentityAttributes(const drogon::HttpRequestPtr& request,
                           const auth::IdentityCtx& ctx) {
    request->attributes()->insert("mp_realm", ctx.realm);
    request->attributes()->insert("mp_subject_type", ctx.subjectType);
    request->attributes()->insert("mp_subject_id", ctx.subjectId);
    request->attributes()->insert("mp_merchant_id", ctx.merchantId);
    request->attributes()->insert("mp_merchant_code", ctx.merchantCode);
    request->attributes()->insert("mp_email", ctx.email);
    request->attributes()->insert("mp_role", ctx.role);
    request->attributes()->insert(
        "mp_totp_enrolled",
        ctx.totpEnrolled ? std::string("1") : std::string("0"));
    request->attributes()->insert(
        "mp_auth_method",
        ctx.authMethod.empty() ? std::string("jwt") : ctx.authMethod);
    request->attributes()->insert("mp_api_key_id", ctx.apiKeyId);
    request->attributes()->insert("mp_api_key_environment",
                                  ctx.apiKeyEnvironment);
    request->attributes()->insert(
        "mp_api_key_publishable", ctx.apiKeyPublishable ? std::string("1")
                                                        : std::string("0"));
    request->attributes()->insert("mp_api_key_scopes",
                                  auth::joinApiKeyScopes(ctx.apiKeyScopes));
}

}  // namespace

void AuthFilter::doFilter(const drogon::HttpRequestPtr& req,
                          drogon::FilterCallback&& fcb,
                          drogon::FilterChainCallback&& fccb) {
    if (req->getMethod() == drogon::Options) {
        fccb();
        return;
    }
    // Only a freshly resolved identity may authorize this request; drop any
    // mp_* attributes that might have been left by another filter.
    for (const char* key : {"mp_realm", "mp_subject_type", "mp_subject_id",
                            "mp_merchant_id", "mp_merchant_code", "mp_email",
                            "mp_role", "mp_totp_enrolled", "mp_auth_method",
                            "mp_api_key_id", "mp_api_key_scopes",
                            "mp_api_key_environment",
                            "mp_api_key_publishable"}) {
        req->attributes()->erase(key);
    }
    const std::string token = bearerToken(req);
    const std::string apiKey = presentedApiKey(req, token);

    auto callback = std::move(fcb);
    auto next = std::move(fccb);

    if (!apiKey.empty()) {
        const std::string method = req->getMethodString();
        const std::string path = req->getPath();
        const std::string ip = req->getPeerAddr().toIp();
        const std::string userAgent = req->getHeader("User-Agent");
        drogon::async_run([request = req, apiKey, method, path, ip,
                           userAgent, callback = std::move(callback),
                           next = std::move(next)]() mutable
                          -> drogon::Task<void> {
            try {
                const auth::IdentityCtx ctx =
                    co_await auth::authenticateApiKey(apiKey);
                if (ctx.apiKeyPublishable && method != "GET" &&
                    method != "OPTIONS") {
                    deny(callback, ApiError::forbidden(
                                       "insufficient_scope",
                                       "Publishable API keys are read-only"));
                    co_return;
                }
                const int64_t limit = ctx.apiKeyRateLimitPerMinute > 0
                                          ? ctx.apiKeyRateLimitPerMinute
                                          : 600;
                if (!auth::ApiKeyRateLimiter::instance().allow(
                        ctx.apiKeyId, ctx.merchantId, limit)) {
                    deny(callback, ApiError::tooMany(
                                       "rate_limit_exceeded",
                                       "API key rate limit exceeded"));
                    co_return;
                }
                setIdentityAttributes(request, ctx);
                // Usage logging is best-effort and off the response path.
                drogon::async_run([keyId = ctx.apiKeyId,
                                   merchantId = ctx.merchantId, method, path,
                                   ip, userAgent]() -> drogon::Task<void> {
                    co_await auth::recordApiKeyUsage(keyId, merchantId,
                                                     method, path, ip,
                                                     userAgent);
                });
                next();
            } catch (const ApiError& e) {
                deny(callback, e);
            } catch (const std::exception& e) {
                LOG_ERROR << "AuthFilter API-key resolution failed: "
                          << e.what();
                deny(callback,
                     ApiError::unavailable("auth_unavailable",
                                           "Authentication service unavailable"));
            }
        });
        return;
    }

    if (token.empty()) {
        deny(callback, ApiError::unauthorized("unauthorized",
                                              "Authentication required"));
        return;
    }
    auth::Claims claims;
    try {
        claims = auth::verifyToken(token);
    } catch (const ApiError& e) {
        deny(callback, e);
        return;
    }
    drogon::async_run([request = req, claims = std::move(claims),
                       callback = std::move(callback),
                       next = std::move(next)]() -> drogon::Task<void> {
        try {
            const auto ctx = co_await auth::resolveSubject(claims);
            setIdentityAttributes(request, ctx);
            next();
        } catch (const ApiError& e) {
            deny(callback, e);
        } catch (const std::exception& e) {
            LOG_ERROR << "AuthFilter resolution failed: " << e.what();
            deny(callback,
                 ApiError::unavailable("auth_unavailable",
                                       "Authentication service unavailable"));
        }
    });
}

}  // namespace magmapay
