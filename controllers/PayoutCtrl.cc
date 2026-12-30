#include "PayoutCtrl.h"
#include "../core/auth/ApiKeyService.h"
#include "../core/auth/Identity.h"
#include "../core/compliance/PlatformConfig.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/payments/PayoutService.h"
#include <drogon/drogon.h>
#include <utility>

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
        throw ApiError::badRequest(
            "idempotency_key_required",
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

std::optional<drogon::HttpResponsePtr> requirePayoutRole(
    const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.isMerchant()) {
        return auth::requireRoles(req, {"admin", "finance"});
    }
    return auth::requireRoles(req,
                             {"super_admin", "operator", "finance_admin"});
}

payments::CreatePayoutRequest parsePayoutItem(const Json::Value& body,
                                              const std::string& currencyFallback) {
    payments::CreatePayoutRequest item;
    item.merchant_id = strField(body, "merchantId");
    item.amount_minor = body.isMember("amountMinor") && body["amountMinor"].isNumeric()
                            ? body["amountMinor"].asInt64()
                            : 0;
    item.currency = strField(body, "currency");
    if (item.currency.empty()) item.currency = currencyFallback;
    item.destination_type = strField(body, "destinationType");
    item.destination_ref = strField(body, "destinationRef");
    item.beneficiary_name = strField(body, "beneficiaryName");
    item.network = strField(body, "network");
    item.bank_code = strField(body, "bankCode");
    item.beneficiary_id = strField(body, "beneficiaryId");
    item.rail_preference = strField(body, "railPreference");
    item.callback_url = strField(body, "callbackUrl");
    item.description = strField(body, "description");
    return item;
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> PayoutCtrl::create(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePayoutRole(req)) co_return *err;
        const auto body = jsonBody(req);
        if (!body.isMember("amountMinor") || !body["amountMinor"].isNumeric()) {
            throw ApiError::badRequest(
                "invalid_request", "amountMinor (integer pesewas) is required");
        }
        auto item = parsePayoutItem(body, "");
        item.idempotency_key = idempotencyKey(req, body);
        const auto ctx = auth::identityFromRequest(req);
        // §12.1 step-up: JWT-initiated payouts above the platform threshold
        // require a fresh authenticator code. API keys are exempt (machine
        // credentials governed by scopes + rate limits).
        if (!ctx.isApiKey() && ctx.totpEnrolled) {
            auto db = drogon::app().getDbClient();
            const int64_t threshold =
                co_await compliance::configInt64(
                    db, "payout_stepup_threshold_minor", 5000000);
            if (threshold > 0 && item.amount_minor > threshold) {
                std::string code = strField(body, "totpCode");
                if (code.empty()) code = req->getHeader("X-Totp-Code");
                co_await auth::verifyStepUpTotp(ctx, code);
            }
        }
        auto result = co_await payments::createPayout(ctx, std::move(item));
        auto data = result.payout;
        data["replayed"] = result.replayed;
        co_return api::successResponse(
            data, result.replayed ? drogon::k200OK : drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "PayoutCtrl::create failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "payout_unavailable", "Payout service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> PayoutCtrl::createBulk(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePayoutRole(req)) co_return *err;
        const auto body = jsonBody(req);
        if (!body.isMember("items") || !body["items"].isArray()) {
            throw ApiError::badRequest("invalid_request",
                                       "items (array) is required");
        }
        payments::BulkPayoutRequest bulk;
        bulk.merchant_id = strField(body, "merchantId");
        bulk.batch_key = strField(body, "batchKey");
        if (bulk.batch_key.empty()) bulk.batch_key = idempotencyKey(req, body);
        bulk.currency = strField(body, "currency");
        const std::string batchCurrency = bulk.currency;
        for (const auto& entry : body["items"]) {
            if (!entry.isObject()) {
                throw ApiError::badRequest("invalid_request",
                                           "each item must be a JSON object");
            }
            auto item = parsePayoutItem(entry, batchCurrency);
            item.idempotency_key = strField(entry, "idempotencyKey");
            bulk.items.push_back(std::move(item));
        }
        const auto ctx = auth::identityFromRequest(req);
        co_return api::successResponse(
            co_await payments::createBulkPayouts(ctx, std::move(bulk)),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "PayoutCtrl::createBulk failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "payout_unavailable", "Payout service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> PayoutCtrl::get(
    drogon::HttpRequestPtr req, std::string payoutId) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        co_return api::successResponse(
            co_await payments::getPayout(ctx, payoutId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "PayoutCtrl::get failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "payout_unavailable", "Payout service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> PayoutCtrl::list(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        const std::string merchantId = req->getParameter("merchant_id");
        const std::string status = req->getParameter("status");
        const std::string payoutBatchId = req->getParameter("payout_batch_id");
        const std::string cursorTs = req->getParameter("cursor_ts");
        const std::string cursorId = req->getParameter("cursor_id");
        co_return api::successResponse(co_await payments::listPayouts(
            ctx, merchantId, status, payoutBatchId, limitParam(req), cursorTs,
            cursorId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "PayoutCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "payout_unavailable", "Payout service unavailable"));
    }
}

}  // namespace magmapay
