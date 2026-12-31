#include "SettlementCtrl.h"
#include "../core/auth/ApiKeyService.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/settlement/SettlementService.h"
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

int intField(const Json::Value& body, const char* key, int fallback) {
    if (body.isMember(key) && body[key].isNumeric())
        return body[key].asInt();
    return fallback;
}

bool boolField(const Json::Value& body, const char* key, bool fallback) {
    if (body.isMember(key) && body[key].isBool()) return body[key].asBool();
    return fallback;
}

settlement::PolicyInput policyInputFrom(const Json::Value& body) {
    settlement::PolicyInput in;
    in.merchantId = strField(body, "merchantId");
    in.gatewayId = strField(body, "gatewayId");
    in.scheduleType = strField(body, "scheduleType");
    in.intervalMinutes = intField(body, "intervalMinutes", 0);
    in.cronExpr = strField(body, "cronExpr");
    in.cutoffTime = strField(body, "cutoffTime");
    in.timezone = strField(body, "timezone");
    in.holdMinutes = intField(body, "holdMinutes", 0);
    in.businessDayCalendar = strField(body, "businessDayCalendar");
    in.effectiveFrom = strField(body, "effectiveFrom");
    in.enabled = boolField(body, "enabled", true);
    return in;
}

int limitParam(const drogon::HttpRequestPtr& req) {
    const std::string v = req->getParameter("limit");
    if (v.empty()) return 50;
    try {
        return std::stoi(v);
    } catch (...) {
        return 50;
    }
}

std::optional<drogon::HttpResponsePtr> requirePlatform(
    const drogon::HttpRequestPtr& req) {
    return auth::requireRoles(
        req, {"super_admin", "operator", "finance_admin"});
}

auth::IdentityCtx requireCtx(const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.subjectId.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
    return ctx;
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> SettlementCtrl::listPolicies(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string merchantId = req->getParameter("merchant_id");
        co_return api::successResponse(
            co_await settlement::listPolicies(ctx, merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "SettlementCtrl::listPolicies failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "settlement_unavailable", "Settlement service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> SettlementCtrl::effectivePolicy(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string merchantId = req->getParameter("merchant_id");
        const std::string gatewayId = req->getParameter("gateway_id");
        co_return api::successResponse(
            co_await settlement::effectivePolicy(ctx, merchantId, gatewayId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "SettlementCtrl::effectivePolicy failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "settlement_unavailable", "Settlement service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> SettlementCtrl::createPolicy(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        {
            // §12.1 step-up on settlement policy changes (enrolled operators).
            std::string code = strField(body, "totpCode");
            if (code.empty()) code = req->getHeader("X-Totp-Code");
            co_await auth::verifyStepUpTotp(ctx, code);
        }
        settlement::PolicyInput input = policyInputFrom(body);
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await settlement::createPolicy(ctx, std::move(input), ip),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "SettlementCtrl::createPolicy failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "settlement_unavailable", "Settlement service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> SettlementCtrl::updatePolicy(
    drogon::HttpRequestPtr req, std::string policyId) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        {
            // §12.1 step-up on settlement policy changes (enrolled operators).
            std::string code = strField(body, "totpCode");
            if (code.empty()) code = req->getHeader("X-Totp-Code");
            co_await auth::verifyStepUpTotp(ctx, code);
        }
        settlement::PolicyInput patch = policyInputFrom(body);
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await settlement::updatePolicy(ctx, policyId, std::move(patch),
                                              ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "SettlementCtrl::updatePolicy failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "settlement_unavailable", "Settlement service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> SettlementCtrl::listBatches(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string merchantId = req->getParameter("merchant_id");
        const std::string status = req->getParameter("status");
        const int limit = limitParam(req);
        const std::string cursorTs = req->getParameter("cursor_ts");
        const std::string cursorId = req->getParameter("cursor_id");
        co_return api::successResponse(co_await settlement::listBatches(
            ctx, merchantId, status, limit, cursorTs, cursorId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "SettlementCtrl::listBatches failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "settlement_unavailable", "Settlement service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> SettlementCtrl::evaluate(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        const auto ctx = requireCtx(req);
        const std::string ip = req->getPeerAddr().toIp();
        const settlement::EvaluateResult result =
            co_await settlement::evaluateSettlements(ctx, ip);
        Json::Value d;
        d["merchantsScanned"] = result.merchantsScanned;
        d["batchesReleased"] = result.batchesReleased;
        d["batchesHeld"] = result.batchesHeld;
        d["itemsReleased"] = result.itemsReleased;
        d["itemsHeld"] = result.itemsHeld;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "SettlementCtrl::evaluate failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "settlement_unavailable", "Settlement evaluation failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> SettlementCtrl::getBatch(
    drogon::HttpRequestPtr req, std::string batchId) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await settlement::getBatch(ctx, batchId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "SettlementCtrl::getBatch failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "settlement_unavailable", "Settlement service unavailable"));
    }
}

}  // namespace magmapay
