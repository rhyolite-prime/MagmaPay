#include "PaymentCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/payments/PaymentService.h"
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

std::string idempotencyKey(const drogon::HttpRequestPtr& req,
                           const Json::Value& body) {
    std::string key = req->getHeader("Idempotency-Key");
    if (key.empty()) key = req->getHeader("idempotency-key");
    if (key.empty()) key = strField(body, "idempotencyKey");
    if (key.empty()) {
        throw ApiError::badRequest("idempotency_key_required",
                                   "Idempotency-Key header (or idempotencyKey) is required");
    }
    return key;
}

int limitParam(const drogon::HttpRequestPtr& req) {
    try {
        const std::string v = req->getParameter("limit");
        return v.empty() ? 50 : std::stoi(v);
    } catch (...) {
        return 50;
    }
}

std::optional<drogon::HttpResponsePtr> requirePaymentRole(
    const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.isMerchant()) {
        return auth::requireRoles(req, {"admin", "finance"});
    }
    return auth::requireRoles(req, {"super_admin", "operator", "finance_admin"});
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> PaymentCtrl::create(drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePaymentRole(req)) co_return *err;
        const auto body = jsonBody(req);
        if (!body.isMember("amountMinor") || !body["amountMinor"].isNumeric()) {
            throw ApiError::badRequest("invalid_request",
                                       "amountMinor (integer pesewas) is required");
        }
        payments::CreatePaymentRequest create;
        create.merchant_id = strField(body, "merchantId");
        create.idempotency_key = idempotencyKey(req, body);
        create.amount_minor = body["amountMinor"].asInt64();
        create.currency = strField(body, "currency");
        create.customer_ref = strField(body, "customerRef");
        create.network = strField(body, "network");
        create.rail_preference = strField(body, "railPreference");
        create.callback_url = strField(body, "callbackUrl");
        create.redirect_url = strField(body, "redirectUrl");
        create.description = strField(body, "description");
        const auto ctx = auth::identityFromRequest(req);
        auto result = co_await payments::createPayment(ctx, std::move(create));
        auto data = result.payment;
        data["replayed"] = result.replayed;
        co_return api::successResponse(
            data, result.replayed ? drogon::k200OK : drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "PaymentCtrl::create failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "payment_unavailable", "Payment service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> PaymentCtrl::get(drogon::HttpRequestPtr req,
                                                       std::string paymentId) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized", "Authentication required");
        }
        co_return api::successResponse(co_await payments::getPayment(ctx, paymentId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "PaymentCtrl::get failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "payment_unavailable", "Payment service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> PaymentCtrl::list(drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized", "Authentication required");
        }
        const std::string merchantId = req->getParameter("merchant_id");
        const std::string status = req->getParameter("status");
        const std::string cursorTs = req->getParameter("cursor_ts");
        const std::string cursorId = req->getParameter("cursor_id");
        co_return api::successResponse(co_await payments::listPayments(
            ctx, merchantId, status, limitParam(req), cursorTs, cursorId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "PaymentCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "payment_unavailable", "Payment service unavailable"));
    }
}

}  // namespace magmapay
