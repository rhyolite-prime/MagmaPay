#include "AuthCtrl.h"
#include "../core/auth/AuthService.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include <drogon/drogon.h>

namespace magmapay {
namespace {

Json::Value jsonBody(const drogon::HttpRequestPtr& req) {
    auto body = req->getJsonObject();
    if (!body || !body->isObject()) {
        throw ApiError::badRequest("malformed_json",
                                   "Request body must be a JSON object");
    }
    return *body;
}

std::string reqString(const Json::Value& body, const char* key) {
    if (body.isMember(key) && body[key].isString()) return body[key].asString();
    return {};
}

std::string optString(const Json::Value& body, const char* key,
                      const std::string& fallback) {
    std::string v = reqString(body, key);
    return v.empty() ? fallback : v;
}

Json::Value tokenData(const auth::LoginBeginResult& r) {
    Json::Value d;
    d["token"] = r.issued.token;
    d["tokenType"] = "Bearer";
    d["expiresIn"] = r.issued.expiresInSeconds;
    d["requiresTwoFactorAuth"] = r.requiresTwoFactorAuth;
    d["identity"] = auth::identityToJson(r.identity);
    return d;
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> AuthCtrl::login(drogon::HttpRequestPtr req) {
    try {
        const auto body = jsonBody(req);
        const std::string realm = optString(body, "realm", "merchant");
        const std::string merchantCode = reqString(body, "merchantCode");
        const std::string email = reqString(body, "email");
        const std::string password = reqString(body, "password");
        if (email.empty() || password.empty()) {
            throw ApiError::badRequest("invalid_request",
                                       "email and password are required");
        }
        auto result = co_await auth::beginLogin(realm, merchantCode, email, password);
        if (result.hasToken) {
            co_return api::successResponse(tokenData(result));
        }
        Json::Value d;
        d["requiresTwoFactorAuth"] = true;
        d["challengeId"] = result.challengeId;
        d["expiresIn"] = result.expiresInSeconds;
        d["enrollmentRequired"] = result.enrollmentRequired;
        if (result.enrollmentRequired) {
            // Enrollment secret is returned exactly once (QR + manual entry).
            // It is never persisted in plaintext and never re-shown.
            d["secret"] = result.secret;
            d["issuer"] = result.issuer;
            d["accountLabel"] = result.accountLabel;
        }
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "AuthCtrl::login failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "Authentication service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> AuthCtrl::verifyTotp(drogon::HttpRequestPtr req) {
    try {
        const auto body = jsonBody(req);
        const std::string challengeId = reqString(body, "challengeId");
        const std::string code = reqString(body, "code");
        if (challengeId.empty() || code.empty()) {
            throw ApiError::badRequest("invalid_request",
                                       "challengeId and code are required");
        }
        auto result = co_await auth::verifyTotp(challengeId, code);
        co_return api::successResponse(tokenData(result));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "AuthCtrl::verifyTotp failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "Authentication service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> AuthCtrl::me(drogon::HttpRequestPtr req) {
    co_return api::successResponse(
        auth::identityToJson(auth::identityFromRequest(req)));
}

drogon::Task<drogon::HttpResponsePtr> AuthCtrl::logout(drogon::HttpRequestPtr /*req*/) {
    // Stateless JWT: nothing to revoke server-side yet (session denylist is
    // Phase 8 hardening). The BFF clears the mp_session cookie on logout.
    Json::Value d;
    d["loggedOut"] = true;
    co_return api::successResponse(d);
}

drogon::Task<drogon::HttpResponsePtr> AuthCtrl::changePassword(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        const auto body = jsonBody(req);
        const std::string currentPassword = reqString(body, "currentPassword");
        const std::string newPassword = reqString(body, "newPassword");
        if (currentPassword.empty() || newPassword.empty()) {
            throw ApiError::badRequest(
                "invalid_request", "currentPassword and newPassword are required");
        }
        co_await auth::changePassword(ctx, currentPassword, newPassword);
        Json::Value d;
        d["changed"] = true;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "AuthCtrl::changePassword failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "Password change failed"));
    }
}

}  // namespace magmapay
