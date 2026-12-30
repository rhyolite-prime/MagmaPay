#include "TeamCtrl.h"
#include "../core/auth/ApiKeyService.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/portal/TeamService.h"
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

std::string strField(const Json::Value& body, const char* key) {
    if (body.isMember(key) && body[key].isString()) return body[key].asString();
    return {};
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> TeamCtrl::list(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        const std::string merchantId = req->getParameter("merchant_id");
        co_return api::successResponse(
            co_await portal::listTeamUsers(ctx, merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "TeamCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "Team service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> TeamCtrl::create(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        const auto body = jsonBody(req);
        portal::TeamUserInput input;
        input.merchantId = strField(body, "merchantId");
        input.email = strField(body, "email");
        input.role = strField(body, "role");
        input.password = strField(body, "password");
        if (input.email.empty()) {
            throw ApiError::badRequest("invalid_email", "email is required");
        }
        co_return api::successResponse(
            co_await portal::createTeamUser(ctx, std::move(input)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "TeamCtrl::create failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "Team service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> TeamCtrl::update(
    drogon::HttpRequestPtr req, std::string userId) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        const auto body = jsonBody(req);
        const std::string role = strField(body, "role");
        const std::string status = strField(body, "status");
        // §12.1 step-up when a role is granted or a user is disabled:
        // requires the caller's authenticator (when enrolled).
        if (!role.empty() || status == "disabled" || status == "locked") {
            std::string code = strField(body, "totpCode");
            if (code.empty()) code = req->getHeader("X-Totp-Code");
            co_await auth::verifyStepUpTotp(ctx, code);
        }
        co_return api::successResponse(
            co_await portal::updateTeamUser(ctx, userId, role, status));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "TeamCtrl::update failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "Team service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> TeamCtrl::resetTotp(
    drogon::HttpRequestPtr req, std::string userId) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        co_return api::successResponse(
            co_await portal::resetTeamUserTotp(ctx, userId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "TeamCtrl::resetTotp failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "Team service unavailable"));
    }
}

}  // namespace magmapay
