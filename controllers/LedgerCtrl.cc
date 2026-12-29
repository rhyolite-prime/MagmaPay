#include "LedgerCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/ledger/LedgerService.h"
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

std::optional<drogon::HttpResponsePtr> requireTransferRole(
    const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.isMerchant()) {
        return auth::requireRoles(req, {"admin", "finance"});
    }
    return auth::requireRoles(req, {"super_admin", "operator", "finance_admin"});
}

Json::Value transferData(const ledger::TransferResult& r) {
    Json::Value d;
    d["transactionId"] = r.transactionId;
    d["status"] = "succeeded";
    d["replayed"] = r.replayed;
    d["fromAvailableAfterMinor"] = r.fromAvailableAfter;
    d["toAvailableAfterMinor"] = r.toAvailableAfter;
    return d;
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> LedgerCtrl::transfer(drogon::HttpRequestPtr req) {
    try {
        if (auto err = requireTransferRole(req)) co_return *err;
        const auto body = jsonBody(req);
        ledger::TransferRequest tr;
        tr.idempotencyKey = idempotencyKey(req, body);
        tr.fromWalletId = strField(body, "fromWalletId");
        tr.toWalletId = strField(body, "toWalletId");
        tr.currency = strField(body, "currency");
        tr.reference = strField(body, "reference");
        if (!body.isMember("amountMinor") || !body["amountMinor"].isNumeric()) {
            throw ApiError::badRequest("invalid_request",
                                       "amountMinor (integer pesewas) is required");
        }
        tr.amountMinor = body["amountMinor"].asInt64();
        if (body.isMember("feeBps") && body["feeBps"].isNumeric()) {
            tr.feeBps = body["feeBps"].asInt();
            if (tr.feeBps < 0 || tr.feeBps > 10000) {
                throw ApiError::badRequest("invalid_request",
                                           "feeBps must be between 0 and 10000");
            }
        }
        const auto ctx = auth::identityFromRequest(req);
        auto result = co_await ledger::transferInternal(ctx, std::move(tr));
        co_return api::successResponse(transferData(result));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "LedgerCtrl::transfer failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "ledger_unavailable", "Ledger service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> LedgerCtrl::reverse(drogon::HttpRequestPtr req) {
    try {
        if (auto err = requireTransferRole(req)) co_return *err;
        const auto body = jsonBody(req);
        ledger::ReversalRequest rev;
        rev.idempotencyKey = idempotencyKey(req, body);
        rev.transactionId = strField(body, "transactionId");
        rev.reason = strField(body, "reason");
        const auto ctx = auth::identityFromRequest(req);
        auto result = co_await ledger::reverseTransaction(ctx, std::move(rev));
        auto d = transferData(result);
        d["reversesTransactionId"] = rev.transactionId;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "LedgerCtrl::reverse failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "ledger_unavailable", "Ledger service unavailable"));
    }
}

}  // namespace magmapay
