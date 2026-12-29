#include "MerchantCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/merchants/MerchantService.h"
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

bool boolField(const Json::Value& body, const char* key, bool fallback) {
    if (body.isMember(key) && body[key].isBool()) return body[key].asBool();
    return fallback;
}

int limitParam(const drogon::HttpRequestPtr& req) {
    try {
        const std::string v = req->getParameter("limit");
        return v.empty() ? 50 : std::stoi(v);
    } catch (...) {
        return 50;
    }
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> MerchantCtrl::create(drogon::HttpRequestPtr req) {
    try {
        if (auto err = auth::requireRoles(req, {"super_admin", "operator"})) {
            co_return *err;
        }
        const auto body = jsonBody(req);
        merchants::CreateMerchantRequest create;
        create.merchantCode = strField(body, "merchantCode");
        create.legalName = strField(body, "legalName");
        create.tier = strField(body, "tier");
        create.riskLevel = strField(body, "riskLevel");
        create.requireTotp = boolField(body, "requireTotp", true);
        create.adminEmail = strField(body, "adminEmail");
        create.adminPassword = strField(body, "adminPassword");
        auto result = co_await merchants::createMerchant(std::move(create));
        Json::Value d;
        d["merchant"] = result.merchant;
        d["adminEmail"] = create.adminEmail;
        if (!result.temporaryPassword.empty()) {
            // Generated admin password, returned exactly once.
            d["temporaryPassword"] = result.temporaryPassword;
        }
        co_return api::successResponse(d, drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantCtrl::create failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "merchant_unavailable", "Merchant service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantCtrl::get(drogon::HttpRequestPtr req,
                                                        std::string merchantId) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.isMerchant() && ctx.merchantId != merchantId) {
            throw ApiError::forbidden("forbidden",
                                      "Merchants can only read their own record");
        }
        co_return api::successResponse(co_await merchants::getMerchant(merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantCtrl::get failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "merchant_unavailable", "Merchant service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantCtrl::list(drogon::HttpRequestPtr req) {
    try {
        if (auto err = auth::requireRoles(
                req, {"super_admin", "operator", "finance_admin"})) {
            co_return *err;
        }
        const std::string cursorTs = req->getParameter("cursor_ts");
        const std::string cursorId = req->getParameter("cursor_id");
        co_return api::successResponse(
            co_await merchants::listMerchants(limitParam(req), cursorTs, cursorId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "merchant_unavailable", "Merchant service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantCtrl::updateStatus(
    drogon::HttpRequestPtr req, std::string merchantId) {
    try {
        if (auto err = auth::requireRoles(req, {"super_admin", "operator"})) {
            co_return *err;
        }
        const auto body = jsonBody(req);
        const std::string status = strField(body, "status");
        const std::string kycStatus = strField(body, "kycStatus");
        co_return api::successResponse(
            co_await merchants::setMerchantStatus(merchantId, status, kycStatus));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantCtrl::updateStatus failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "merchant_unavailable", "Merchant service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantCtrl::getLimits(
    drogon::HttpRequestPtr req, std::string merchantId) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.isMerchant() && ctx.merchantId != merchantId) {
            throw ApiError::forbidden("forbidden",
                                      "Merchants can only read their own limits");
        }
        co_return api::successResponse(
            co_await merchants::getMerchantLimits(merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantCtrl::getLimits failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "merchant_unavailable", "Merchant service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantCtrl::upsertLimit(
    drogon::HttpRequestPtr req, std::string merchantId) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.isMerchant()) {
            if (auto err = auth::requireRoles(req, {"admin", "finance"})) {
                co_return *err;
            }
            if (ctx.merchantId != merchantId) {
                throw ApiError::forbidden("forbidden",
                                          "Merchants can only set their own limits");
            }
        } else if (auto err = auth::requireRoles(req, {"super_admin", "operator"})) {
            co_return *err;
        }
        const auto body = jsonBody(req);
        const std::string kind = strField(body, "kind");
        const bool hasDaily = body.isMember("dailyLimitMinor") &&
                              !body["dailyLimitMinor"].isNull();
        const bool hasPerTxn = body.isMember("perTxnMaxMinor") &&
                               !body["perTxnMaxMinor"].isNull();
        if (kind != "payout" && kind != "transfer") {
            throw ApiError::badRequest("invalid_limit",
                                       "kind must be payout or transfer");
        }
        if ((hasDaily && !body["dailyLimitMinor"].isNumeric()) ||
            (hasPerTxn && !body["perTxnMaxMinor"].isNumeric())) {
            throw ApiError::badRequest("invalid_limit",
                                       "Limits must be integer minor units");
        }
        const std::string railId = strField(body, "railId");
        co_return api::successResponse(co_await merchants::upsertMerchantLimit(
            merchantId, railId, kind, hasDaily,
            hasDaily ? body["dailyLimitMinor"].asInt64() : 0, hasPerTxn,
            hasPerTxn ? body["perTxnMaxMinor"].asInt64() : 0));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantCtrl::upsertLimit failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "merchant_unavailable", "Merchant service unavailable"));
    }
}

}  // namespace magmapay
