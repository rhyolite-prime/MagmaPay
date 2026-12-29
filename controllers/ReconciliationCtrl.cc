#include "ReconciliationCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/settlement/ReconciliationService.h"
#include <drogon/drogon.h>
#include <ctime>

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

std::string strFieldOr(const Json::Value& body, const char* key,
                       const std::string& fallback) {
    std::string v = strField(body, key);
    return v.empty() ? fallback : v;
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

auth::IdentityCtx requireCtx(const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.subjectId.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
    return ctx;
}

std::optional<drogon::HttpResponsePtr> requirePlatform(
    const drogon::HttpRequestPtr& req) {
    return auth::requireRoles(
        req, {"super_admin", "operator", "finance_admin"});
}

std::string utcDate(std::time_t t) {
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    return buf;
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> ReconciliationCtrl::ingest(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        recon::IngestInput input;
        input.gatewayId = strField(body, "gatewayId");
        input.periodStart = strField(body, "periodStart");
        input.periodEnd = strField(body, "periodEnd");
        input.source = strFieldOr(body, "source", "api");
        if (!body.isMember("lines") || !body["lines"].isArray()) {
            throw ApiError::badRequest("invalid_statement",
                                       "lines array is required");
        }
        for (const auto& item : body["lines"]) {
            if (!item.isObject()) {
                throw ApiError::badRequest("invalid_line",
                                           "Each line must be an object");
            }
            recon::StatementLineInput line;
            line.externalRef = strField(item, "externalRef");
            line.kind = strFieldOr(item, "kind", "collection");
            line.amountMinor =
                item.isMember("amountMinor") && item["amountMinor"].isNumeric()
                    ? item["amountMinor"].asInt64()
                    : -1;
            line.currency = strFieldOr(item, "currency", "GHS");
            line.occurredAt = strField(item, "occurredAt");
            input.lines.push_back(std::move(line));
        }
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await recon::ingestStatement(ctx, std::move(input), ip),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReconciliationCtrl::ingest failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "recon_unavailable", "Statement ingestion failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ReconciliationCtrl::match(
    drogon::HttpRequestPtr req, std::string statementId) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        const auto ctx = requireCtx(req);
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await recon::matchStatement(ctx, statementId, ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReconciliationCtrl::match failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "recon_unavailable", "Matching failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ReconciliationCtrl::listStatements(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        (void)requireCtx(req);
        const std::string gatewayId = req->getParameter("gateway_id");
        const int limit = limitParam(req);
        const std::string cursorTs = req->getParameter("cursor_ts");
        const std::string cursorId = req->getParameter("cursor_id");
        co_return api::successResponse(co_await recon::listStatements(
            gatewayId, limit, cursorTs, cursorId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReconciliationCtrl::listStatements failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "recon_unavailable", "Reconciliation service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ReconciliationCtrl::listBreaks(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string gatewayId = req->getParameter("gateway_id");
        const std::string status = req->getParameter("status");
        const std::string merchantId = req->getParameter("merchant_id");
        const int limit = limitParam(req);
        const std::string cursorTs = req->getParameter("cursor_ts");
        const std::string cursorId = req->getParameter("cursor_id");
        co_return api::successResponse(co_await recon::listBreaks(
            ctx, gatewayId, status, merchantId, limit, cursorTs, cursorId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReconciliationCtrl::listBreaks failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "recon_unavailable", "Reconciliation service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ReconciliationCtrl::resolveBreak(
    drogon::HttpRequestPtr req, std::string breakId) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        const std::string status = strField(body, "status");
        const std::string note = strField(body, "resolutionNote");
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await recon::resolveBreak(ctx, breakId, status, note, ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReconciliationCtrl::resolveBreak failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "recon_unavailable", "Break update failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ReconciliationCtrl::report(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        (void)requireCtx(req);
        const std::string gatewayId = req->getParameter("gateway_id");
        std::string from = req->getParameter("from");
        std::string to = req->getParameter("to");
        if (from.empty() || to.empty()) {
            const std::time_t now = std::time(nullptr);
            if (to.empty()) to = utcDate(now);
            if (from.empty()) from = utcDate(now - 29 * 86400);
        }
        const std::string format = req->getParameter("format");
        const recon::ReconReport rep =
            co_await recon::buildReport(gatewayId, from, to);
        if (format == "csv") {
            auto resp = drogon::HttpResponse::newHttpResponse();
            resp->setBody(recon::reconciliationReportToCsv(rep));
            resp->setContentTypeCode(drogon::CT_TEXT_CSV);
            resp->setStatusCode(drogon::k200OK);
            co_return resp;
        }
        Json::Value d;
        d["gatewayId"] = rep.gatewayId;
        Json::Value period;
        period["from"] = rep.from;
        period["to"] = rep.to;
        d["period"] = period;
        d["internalCount"] = rep.internalCount;
        d["internalGrossMinor"] = rep.internalGrossMinor;
        d["internalFeeMinor"] = rep.internalFeeMinor;
        d["railLineCount"] = rep.railLineCount;
        d["railGrossMinor"] = rep.railGrossMinor;
        d["matchedCount"] = rep.matchedCount;
        d["matchedGrossMinor"] = rep.matchedGrossMinor;
        d["mismatchedCount"] = rep.mismatchedCount;
        d["unmatchedCount"] = rep.unmatchedCount;
        d["missingCount"] = rep.missingCount;
        d["openBreaks"] = rep.openBreaks;
        d["resolvedBreaks"] = rep.resolvedBreaks;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReconciliationCtrl::report failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "recon_unavailable", "Reconciliation report failed"));
    }
}

}  // namespace magmapay
