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

    bool isPlatform() const { return realm == "platform"; }
    bool isMerchant() const { return realm == "merchant"; }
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

}  // namespace magmapay::auth
