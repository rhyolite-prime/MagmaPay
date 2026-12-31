#include "ComplianceCtrl.h"
#include "../core/auth/ApiKeyService.h"
#include "../core/auth/Identity.h"
#include "../core/compliance/ComplianceService.h"
#include "../core/compliance/KycService.h"
#include "../core/compliance/MonitoringService.h"
#include "../core/compliance/SarService.h"
#include "../core/compliance/ScreeningService.h"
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

Json::Value optionalJsonBody(const drogon::HttpRequestPtr& req) {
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
    return code;
}

auth::IdentityCtx requireCtx(const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.subjectId.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
    return ctx;
}

std::string ipOf(const drogon::HttpRequestPtr& req) {
    return req->getPeerAddr().toIp();
}

int intParam(const drogon::HttpRequestPtr& req, const char* name,
             int fallback) {
    try {
        const std::string v = req->getParameter(name);
        return v.empty() ? fallback : std::stoi(v);
    } catch (...) {
        return fallback;
    }
}

drogon::HttpResponsePtr unavailable(const char* what) {
    LOG_ERROR << "ComplianceCtrl failed: " << what;
    return api::errorResponse(
        ApiError::unavailable("compliance_unavailable",
                              "Compliance service unavailable"));
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::kycSummary(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::getKycSummary(
                ctx, req->getParameter("merchant_id")));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::addDocument(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::addKycDocument(
                ctx, strField(body, "merchantId"), strField(body, "docType"),
                strField(body, "documentRef"), ipOf(req)),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::listDocuments(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::listKycDocuments(
                ctx, req->getParameter("merchant_id")));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::reviewDocument(
    drogon::HttpRequestPtr req, std::string documentId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::reviewKycDocument(
                ctx, documentId, strField(body, "decision"),
                strField(body, "note"), ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::submitKyc(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = optionalJsonBody(req);
        co_return api::successResponse(
            co_await compliance::submitKyc(ctx, strField(body, "merchantId"),
                                            ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::reviewKyc(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::reviewKyc(
                ctx, strField(body, "merchantId"), strField(body, "decision"),
                strField(body, "riskLevel"), ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::recordConsent(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::recordMerchantConsent(
                ctx, strField(body, "merchantId"), strField(body, "version"),
                ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::listAlerts(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::listAlerts(
                ctx, req->getParameter("merchant_id"),
                req->getParameter("status"), req->getParameter("severity"),
                intParam(req, "limit", 50)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::updateAlert(
    drogon::HttpRequestPtr req, std::string alertId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::updateAlert(
                ctx, alertId, strField(body, "status"),
                strField(body, "assignedTo"),
                strField(body, "resolutionNote"), ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::listEntries(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const bool activeOnly = req->getParameter("active_only") != "false";
        co_return api::successResponse(
            co_await compliance::listSanctionsEntries(ctx, activeOnly));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::addEntry(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::addSanctionsEntry(
                ctx, strField(body, "source"), strField(body, "entryType"),
                strField(body, "name"), strField(body, "aliases"),
                strField(body, "country"), ipOf(req)),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::updateEntry(
    drogon::HttpRequestPtr req, std::string entryId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        bool active = true;
        if (body.isMember("active") && body["active"].isBool()) {
            active = body["active"].asBool();
        }
        co_return api::successResponse(
            co_await compliance::setSanctionsEntryActive(ctx, entryId, active,
                                                        ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::runScreening(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::runManualScreening(
                ctx, strField(body, "merchantId"), strField(body, "kind"),
                strField(body, "name"), strField(body, "subjectId")));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::listRules(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::listMonitoringRules(ctx));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::updateRule(
    drogon::HttpRequestPtr req, std::string code) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        const bool hasEnabled = body.isMember("enabled");
        const bool enabled = hasEnabled && body["enabled"].isBool()
                                 ? body["enabled"].asBool()
                                 : false;
        const int64_t thresholdCount =
            body.isMember("thresholdCount") && body["thresholdCount"].isIntegral()
                ? body["thresholdCount"].asInt64()
                : -1;
        const int64_t thresholdMinor =
            body.isMember("thresholdMinor") && body["thresholdMinor"].isIntegral()
                ? body["thresholdMinor"].asInt64()
                : -1;
        co_return api::successResponse(
            co_await compliance::updateMonitoringRule(
                ctx, code, hasEnabled, enabled, thresholdCount, thresholdMinor,
                strField(body, "severity"), ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::evaluate(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        // Role gate: reuse the rules-list authorization (compliance roles).
        (void)co_await compliance::listMonitoringRules(ctx);
        const auto summary = co_await compliance::runMonitoringEvaluation();
        Json::Value out;
        out["rulesRun"] = summary.rulesRun;
        out["merchantsEvaluated"] = summary.merchantsEvaluated;
        out["alertsCreated"] = summary.alertsCreated;
        co_return api::successResponse(out);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::createSar(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::createSarCase(
                ctx, strField(body, "alertId"), strField(body, "merchantId"),
                strField(body, "subjectName"), strField(body, "subjectRef"),
                strField(body, "narrative"), ipOf(req)),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::listSar(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::listSarCases(
                ctx, req->getParameter("status"),
                req->getParameter("merchant_id")));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::getSar(
    drogon::HttpRequestPtr req, std::string caseId) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::getSarCase(ctx, caseId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::approveSar(
    drogon::HttpRequestPtr req, std::string caseId) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::transitionSarCase(ctx, caseId, "approve", "",
                                                    ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::rejectSar(
    drogon::HttpRequestPtr req, std::string caseId) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::transitionSarCase(ctx, caseId, "reject", "",
                                                    ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::fileSar(
    drogon::HttpRequestPtr req, std::string caseId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = optionalJsonBody(req);
        co_return api::successResponse(
            co_await compliance::transitionSarCase(
                ctx, caseId, "file", strField(body, "fiuReference"),
                ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::exportSar(
    drogon::HttpRequestPtr req, std::string caseId) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::exportSarCase(ctx, caseId, ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::erasure(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_await auth::verifyStepUpTotp(ctx, totpCodeFrom(req, body));
        co_return api::successResponse(
            co_await compliance::eraseSubject(
                ctx, strField(body, "merchantId"), strField(body, "email"),
                strField(body, "reason"), ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::runRetention(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::runRetentionJob(ctx, ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ComplianceCtrl::opsSummary(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::opsSummary(ctx));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

}  // namespace magmapay
