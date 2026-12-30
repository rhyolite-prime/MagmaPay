#include "ApiKeyCtrl.h"
#include "../core/auth/ApiKeyService.h"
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

Json::Value jsonBodyOrEmpty(const drogon::HttpRequestPtr& req) {
    auto body = req->getJsonObject();
    if (!body || !body->isObject()) return Json::Value(Json::objectValue);
    return *body;
}

std::string strField(const Json::Value& body, const char* key) {
    if (body.isMember(key) && body[key].isString()) return body[key].asString();
    return {};
}

std::string totpCodeFrom(const drogon::HttpRequestPtr& req,
                         const Json::Value& body) {
    std::string code = strField(body, "totpCode");
    if (code.empty()) code = req->getHeader("X-Totp-Code");
    if (code.empty()) code = req->getHeader("x-totp-code");
    return code;
}

auth::IdentityCtx requireCtx(const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.subjectId.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
    return ctx;
}

void requireKeyReader(const auth::IdentityCtx& ctx) {
    if (ctx.isApiKey()) {
        throw ApiError::forbidden("forbidden",
                                  "API keys cannot manage API keys");
    }
    if (ctx.isPlatform()) {
        if (ctx.role == "super_admin" || ctx.role == "operator" ||
            ctx.role == "finance_admin")
            return;
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    if (ctx.role != "admin" && ctx.role != "finance") {
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> ApiKeyCtrl::list(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        requireKeyReader(ctx);
        const std::string merchantId = req->getParameter("merchant_id");
        co_return api::successResponse(
            co_await auth::listApiKeys(ctx, merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ApiKeyCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "API key service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ApiKeyCtrl::create(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_await auth::verifyStepUpTotp(ctx, totpCodeFrom(req, body));
        auth::CreateApiKeyInput input;
        input.merchantId = strField(body, "merchantId");
        input.name = strField(body, "name");
        input.kind = strField(body, "kind");
        if (input.kind.empty()) input.kind = "secret";
        input.environment = strField(body, "environment");
        if (input.environment.empty()) input.environment = "sandbox";
        input.expiresAt = strField(body, "expiresAt");
        if (body.isMember("rateLimitPerMinute") &&
            body["rateLimitPerMinute"].isNumeric()) {
            input.rateLimitPerMinute = body["rateLimitPerMinute"].asInt();
        }
        if (body.isMember("scopes") && body["scopes"].isArray()) {
            for (const auto& item : body["scopes"]) {
                if (item.isString()) input.scopes.push_back(item.asString());
            }
        } else if (body.isMember("scopes") && body["scopes"].isString()) {
            input.scopes =
                auth::parseApiKeyScopes(body["scopes"].asString());
        }
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await auth::createApiKey(ctx, std::move(input), ip),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ApiKeyCtrl::create failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "API key could not be created"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ApiKeyCtrl::revoke(
    drogon::HttpRequestPtr req, std::string keyId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBodyOrEmpty(req);
        co_await auth::verifyStepUpTotp(ctx, totpCodeFrom(req, body));
        const std::string ip = req->getPeerAddr().toIp();
        co_await auth::revokeApiKey(ctx, keyId, ip);
        Json::Value d;
        d["revoked"] = true;
        d["id"] = keyId;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ApiKeyCtrl::revoke failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "API key could not be revoked"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ApiKeyCtrl::rotate(
    drogon::HttpRequestPtr req, std::string keyId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBodyOrEmpty(req);
        co_await auth::verifyStepUpTotp(ctx, totpCodeFrom(req, body));
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await auth::rotateApiKey(ctx, keyId, ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ApiKeyCtrl::rotate failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "auth_unavailable", "API key could not be rotated"));
    }
}

}  // namespace magmapay
