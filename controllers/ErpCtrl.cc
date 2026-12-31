#include "ErpCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../integrations/erp/ErpService.h"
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

auth::IdentityCtx requireCtx(const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.subjectId.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
    return ctx;
}

std::string utcDate(std::time_t t) {
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    return buf;
}

void windowFromBody(const drogon::HttpRequestPtr& req,
                    const Json::Value& body, std::string& from,
                    std::string& to) {
    from = strField(body, "from");
    to = strField(body, "to");
    if (from.empty()) from = req->getParameter("from");
    if (to.empty()) to = req->getParameter("to");
    const std::time_t now = std::time(nullptr);
    if (to.empty()) to = utcDate(now);
    if (from.empty()) from = utcDate(now - 29 * 86400);
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> ErpCtrl::createConnection(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        erp::ConnectionInput input;
        input.merchantId = strField(body, "merchantId");
        input.provider = strField(body, "provider");
        input.name = strField(body, "name");
        input.baseUrl = strField(body, "baseUrl");
        input.apiKeyRef = strField(body, "apiKeyRef");
        input.status = strField(body, "status");
        if (body.isMember("fieldMapping") && body["fieldMapping"].isObject()) {
            input.fieldMapping = body["fieldMapping"];
        }
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await erp::createConnection(ctx, std::move(input), ip),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ErpCtrl::createConnection failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "erp_unavailable", "ERP service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ErpCtrl::listConnections(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string merchantId = req->getParameter("merchant_id");
        co_return api::successResponse(
            co_await erp::listConnections(ctx, merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ErpCtrl::listConnections failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "erp_unavailable", "ERP service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ErpCtrl::updateConnection(
    drogon::HttpRequestPtr req, std::string connectionId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        erp::ConnectionPatch patch;
        patch.name = strField(body, "name");
        patch.baseUrl = strField(body, "baseUrl");
        patch.apiKeyRef = strField(body, "apiKeyRef");
        patch.status = strField(body, "status");
        if (body.isMember("fieldMapping")) {
            patch.hasFieldMapping = true;
            patch.fieldMapping = body["fieldMapping"];
        }
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await erp::updateConnection(ctx, connectionId,
                                           std::move(patch), ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ErpCtrl::updateConnection failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "erp_unavailable", "ERP service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ErpCtrl::pull(
    drogon::HttpRequestPtr req, std::string connectionId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        std::string from, to;
        windowFromBody(req, body, from, to);
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await erp::pullSync(ctx, connectionId, from, to, ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ErpCtrl::pull failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "erp_unavailable", "ERP sync failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ErpCtrl::push(
    drogon::HttpRequestPtr req, std::string connectionId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        std::string from, to;
        windowFromBody(req, body, from, to);
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await erp::pushSync(ctx, connectionId, from, to, ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ErpCtrl::push failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "erp_unavailable", "ERP push failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ErpCtrl::exportTxns(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string merchantId = req->getParameter("merchant_id");
        const std::string connectionId = req->getParameter("connection_id");
        const std::string provider = req->getParameter("provider");
        const std::string format = req->getParameter("format");
        std::string from = req->getParameter("from");
        std::string to = req->getParameter("to");
        if (from.empty() || to.empty()) {
            const std::time_t now = std::time(nullptr);
            if (to.empty()) to = utcDate(now);
            if (from.empty()) from = utcDate(now - 29 * 86400);
        }
        const erp::ExportOutcome out =
            co_await erp::exportTransactions(ctx, merchantId, connectionId,
                                             provider, format, from, to);
        if (out.format == "csv" || out.format == "gl") {
            auto resp = drogon::HttpResponse::newHttpResponse();
            resp->setBody(out.text);
            resp->setContentTypeCode(drogon::CT_TEXT_CSV);
            resp->setStatusCode(drogon::k200OK);
            co_return resp;
        }
        Json::Value d;
        d["provider"] = out.provider;
        d["format"] = out.format;
        Json::Value period;
        period["from"] = from;
        period["to"] = to;
        d["period"] = period;
        d["recordCount"] = out.recordCount;
        d["records"] = out.records;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ErpCtrl::exportTxns failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "erp_unavailable", "ERP export failed"));
    }
}

}  // namespace magmapay
