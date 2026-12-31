#include "BeneficiaryCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/auth/ApiKeyService.h"
#include "../core/payments/BeneficiaryService.h"
#include <drogon/drogon.h>
#include <cctype>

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

std::string totpCodeFrom(const drogon::HttpRequestPtr& req,
                         const Json::Value& body) {
    std::string code = strField(body, "totpCode");
    if (code.empty()) code = req->getHeader("X-Totp-Code");
    return code;
}

int limitParam(const drogon::HttpRequestPtr& req) {
    try {
        const std::string v = req->getParameter("limit");
        return v.empty() ? 50 : std::stoi(v);
    } catch (...) {
        return 50;
    }
}

bool isUuidLike(const std::string& s) {
    if (s.size() != 36) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else if (!std::isxdigit(static_cast<unsigned char>(s[i]))) {
            return false;
        }
    }
    return true;
}

std::optional<drogon::HttpResponsePtr> requireWriteRole(
    const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.isMerchant()) {
        return auth::requireRoles(req, {"admin", "finance"});
    }
    return auth::requireRoles(req, {"super_admin", "operator", "finance_admin"});
}

void requireUuid(const std::string& id) {
    if (!isUuidLike(id)) {
        throw ApiError::notFound("beneficiary_not_found",
                                 "Beneficiary not found");
    }
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> BeneficiaryCtrl::create(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requireWriteRole(req)) co_return *err;
        const auto body = jsonBody(req);
        beneficiaries::Beneficiary input;
        input.merchantId = strField(body, "merchantId");
        input.name = strField(body, "name");
        input.type = strField(body, "type");
        input.destinationRef = strField(body, "destinationRef");
        input.network = strField(body, "network");
        input.bankCode = strField(body, "bankCode");
        input.alias = strField(body, "alias");
        const auto ctx = auth::identityFromRequest(req);
        // FR-16/§12.1: step-up TOTP on beneficiary add (when enrolled).
        co_await auth::verifyStepUpTotp(ctx, totpCodeFrom(req, body));
        co_return api::successResponse(
            co_await beneficiaries::createBeneficiary(ctx, std::move(input)),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "BeneficiaryCtrl::create failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "beneficiary_unavailable", "Beneficiary service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> BeneficiaryCtrl::list(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        const std::string merchantId = req->getParameter("merchant_id");
        const std::string cursorTs = req->getParameter("cursor_ts");
        const std::string cursorId = req->getParameter("cursor_id");
        co_return api::successResponse(co_await beneficiaries::listBeneficiaries(
            ctx, merchantId, limitParam(req), cursorTs, cursorId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "BeneficiaryCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "beneficiary_unavailable", "Beneficiary service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> BeneficiaryCtrl::get(
    drogon::HttpRequestPtr req, std::string beneficiaryId) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        requireUuid(beneficiaryId);
        co_return api::successResponse(
            co_await beneficiaries::getBeneficiary(ctx, beneficiaryId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "BeneficiaryCtrl::get failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "beneficiary_unavailable", "Beneficiary service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> BeneficiaryCtrl::disable(
    drogon::HttpRequestPtr req, std::string beneficiaryId) {
    try {
        if (auto err = requireWriteRole(req)) co_return *err;
        requireUuid(beneficiaryId);
        const auto ctx = auth::identityFromRequest(req);
        // Step-up on beneficiary change (disable); code via header/body.
        co_await auth::verifyStepUpTotp(ctx, totpCodeFrom(req, Json::Value()));
        co_return api::successResponse(
            co_await beneficiaries::disableBeneficiary(ctx, beneficiaryId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "BeneficiaryCtrl::disable failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "beneficiary_unavailable", "Beneficiary service unavailable"));
    }
}

}  // namespace magmapay
