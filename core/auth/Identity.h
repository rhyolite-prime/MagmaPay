#pragma once

#include <drogon/HttpRequest.h>
#include <drogon/HttpResponse.h>
#include <optional>
#include <string>
#include <vector>
#include "../http/ApiEnvelope.h"

namespace magmapay::auth {

// Authenticated portal identity, populated by AuthFilter into request
// attributes (prefixed mp_). Controllers must derive tenant scope from here,
// never from client-supplied merchant_id values (Spec §8.1 tenancy guardrails).
struct IdentityCtx {
    std::string realm;         // "merchant" | "platform"
    std::string subjectType;   // "merchant_user" | "platform_user"
    std::string subjectId;     // uuid text
    std::string merchantId;    // uuid text; empty for platform realm
    std::string merchantCode;  // merchant realm only
    std::string email;
    std::string role;
    bool totpEnrolled = false;
    int sessionVersion = 0;  // JWT sv claim; bumped on password change / TOTP reset

    // Phase 7 API-key authentication (empty/"jwt" for portal sessions).
    std::string authMethod;  // "" | "jwt" | "api_key"
    std::string apiKeyId;
    std::vector<std::string> apiKeyScopes;
    std::string apiKeyEnvironment;    // live | sandbox (api_key only)
    bool apiKeyPublishable = false;   // api_key only
    int64_t apiKeyRateLimitPerMinute = 0;  // api_key only (transient)

    bool isPlatform() const { return realm == "platform"; }
    bool isMerchant() const { return realm == "merchant"; }
    bool isApiKey() const { return authMethod == "api_key"; }
    bool hasScope(const std::string& scope) const {
        for (const auto& granted : apiKeyScopes) {
            if (granted == "*" || granted == scope) return true;
        }
        return false;
    }
};

inline std::string attrString(const drogon::HttpRequestPtr& req, const char* key) {
    // Attributes::get<T> returns a const T& (default-constructed when absent).
    return req->attributes()->get<std::string>(key);
}

inline IdentityCtx identityFromRequest(const drogon::HttpRequestPtr& req) {
    IdentityCtx id;
    id.realm = attrString(req, "mp_realm");
    id.subjectType = attrString(req, "mp_subject_type");
    id.subjectId = attrString(req, "mp_subject_id");
    id.merchantId = attrString(req, "mp_merchant_id");
    id.merchantCode = attrString(req, "mp_merchant_code");
    id.email = attrString(req, "mp_email");
    id.role = attrString(req, "mp_role");
    id.totpEnrolled = attrString(req, "mp_totp_enrolled") == "1";
    id.authMethod = attrString(req, "mp_auth_method");
    id.apiKeyId = attrString(req, "mp_api_key_id");
    id.apiKeyEnvironment = attrString(req, "mp_api_key_environment");
    id.apiKeyPublishable = attrString(req, "mp_api_key_publishable") == "1";
    const std::string scopesCsv = attrString(req, "mp_api_key_scopes");
    std::size_t pos = 0;
    while (pos < scopesCsv.size()) {
        const std::size_t comma = scopesCsv.find(',', pos);
        const std::string one = scopesCsv.substr(
            pos, comma == std::string::npos ? std::string::npos : comma - pos);
        if (!one.empty()) id.apiKeyScopes.push_back(one);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return id;
}

inline Json::Value identityToJson(const IdentityCtx& id) {
    Json::Value j;
    j["realm"] = id.realm;
    j["subjectType"] = id.subjectType;
    j["subjectId"] = id.subjectId;
    j["merchantId"] = id.merchantId.empty() ? Json::nullValue : Json::Value(id.merchantId);
    j["merchantCode"] =
        id.merchantCode.empty() ? Json::nullValue : Json::Value(id.merchantCode);
    j["email"] = id.email;
    j["role"] = id.role;
    j["totpEnrolled"] = id.totpEnrolled;
    j["authMethod"] = id.authMethod.empty() ? Json::Value("jwt")
                                            : Json::Value(id.authMethod);
    if (id.isApiKey()) {
        j["apiKeyId"] = id.apiKeyId;
        j["apiKeyEnvironment"] = id.apiKeyEnvironment;
        j["apiKeyPublishable"] = id.apiKeyPublishable;
        Json::Value arr(Json::arrayValue);
        for (const auto& sc : id.apiKeyScopes) arr.append(sc);
        j["apiKeyScopes"] = arr;
    }
    return j;
}

// Role gate used by controllers (the RbacFilter itself only asserts that an
// authenticated identity is present; per-endpoint role lists live here).
inline std::optional<drogon::HttpResponsePtr> requireRoles(
    const drogon::HttpRequestPtr& req, const std::vector<std::string>& roles) {
    const auto id = identityFromRequest(req);
    if (id.subjectId.empty()) {
        return api::errorResponse(ApiError::unauthorized("unauthorized",
                                                        "Authentication required"));
    }
    for (const auto& role : roles) {
        if (id.role == role) return std::nullopt;
    }
    return api::errorResponse(ApiError::forbidden("forbidden",
                                                  "Insufficient role for this operation"));
}

// Scope gate for API-key actors: JWT (portal) identities are governed by
// RBAC roles instead and pass any scope check. Returns a 403 response when
// an api_key actor lacks `scope` (FR-8.3). Publishable keys are read-only:
// non-GET methods are refused regardless of granted scopes.
inline std::optional<drogon::HttpResponsePtr> requireScope(
    const drogon::HttpRequestPtr& req, const std::string& scope) {
    const auto id = identityFromRequest(req);
    if (id.subjectId.empty()) {
        return api::errorResponse(ApiError::unauthorized("unauthorized",
                                                         "Authentication required"));
    }
    if (!id.isApiKey()) return std::nullopt;
    if (id.apiKeyPublishable && req->getMethod() != drogon::Get) {
        return api::errorResponse(ApiError::forbidden(
            "insufficient_scope",
            "Publishable API keys are read-only"));
    }
    if (!id.hasScope(scope)) {
        return api::errorResponse(ApiError::forbidden(
            "insufficient_scope",
            "API key is missing required scope: " + scope));
    }
    return std::nullopt;
}

}  // namespace magmapay::auth
