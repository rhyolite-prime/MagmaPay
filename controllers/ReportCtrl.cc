#include "ReportCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/reporting/ReportingService.h"
#include <drogon/drogon.h>
#include <ctime>

namespace magmapay {
namespace {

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

reporting::ReportWindow windowFrom(const drogon::HttpRequestPtr& req) {
    reporting::ReportWindow w;
    w.from = req->getParameter("from");
    w.to = req->getParameter("to");
    if (w.from.empty() || w.to.empty()) {
        const std::time_t now = std::time(nullptr);
        if (w.to.empty()) w.to = utcDate(now);
        if (w.from.empty()) w.from = utcDate(now - 29 * 86400);
    }
    return w;
}

drogon::HttpResponsePtr csvResponse(std::string body) {
    auto resp = drogon::HttpResponse::newHttpResponse();
    resp->setBody(std::move(body));
    resp->setContentTypeCode(drogon::CT_TEXT_CSV);
    resp->setStatusCode(drogon::k200OK);
    return resp;
}

Json::Value periodJson(const reporting::ReportWindow& w) {
    Json::Value p;
    p["from"] = w.from;
    p["to"] = w.to;
    return p;
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> ReportCtrl::cashFlow(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string merchantId = req->getParameter("merchant_id");
        const std::string gatewayId = req->getParameter("gateway_id");
        const std::string format = req->getParameter("format");
        const reporting::ReportWindow window = windowFrom(req);
        const auto rows = co_await reporting::cashFlow(
            ctx, merchantId, gatewayId, window);
        if (format == "csv") {
            co_return csvResponse(reporting::cashFlowToCsv(rows, window));
        }
        Json::Value arr(Json::arrayValue);
        for (const auto& r : rows) {
            Json::Value j;
            j["railId"] = r.railId;
            j["currency"] = r.currency;
            j["inflowCount"] = r.inflowCount;
            j["inflowGrossMinor"] = r.inflowGrossMinor;
            j["inflowFeeMinor"] = r.inflowFeeMinor;
            j["payoutCount"] = r.payoutCount;
            j["payoutGrossMinor"] = r.payoutGrossMinor;
            j["payoutFeeMinor"] = r.payoutFeeMinor;
            arr.append(j);
        }
        Json::Value d;
        d["period"] = periodJson(window);
        d["rows"] = arr;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReportCtrl::cashFlow failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "reporting_unavailable", "Cash flow report failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ReportCtrl::fees(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        (void)requireCtx(req);
        const std::string gatewayId = req->getParameter("gateway_id");
        const std::string format = req->getParameter("format");
        const reporting::ReportWindow window = windowFrom(req);
        const auto rows = co_await reporting::feeReport(window, gatewayId);
        if (format == "csv") {
            co_return csvResponse(reporting::feeReportToCsv(rows, window));
        }
        Json::Value arr(Json::arrayValue);
        for (const auto& r : rows) {
            Json::Value j;
            j["day"] = r.day;
            j["railId"] = r.railId;
            j["inflowFeeMinor"] = r.inflowFeeMinor;
            j["payoutFeeMinor"] = r.payoutFeeMinor;
            j["totalFeeMinor"] = r.totalFeeMinor;
            arr.append(j);
        }
        Json::Value d;
        d["period"] = periodJson(window);
        d["rows"] = arr;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReportCtrl::fees failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "reporting_unavailable", "Fee report failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ReportCtrl::settlement(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string merchantId = req->getParameter("merchant_id");
        const std::string format = req->getParameter("format");
        const reporting::ReportWindow window = windowFrom(req);
        const auto rows =
            co_await reporting::settlementReport(ctx, merchantId, window);
        if (format == "csv") {
            co_return csvResponse(
                reporting::settlementReportToCsv(rows, window));
        }
        Json::Value arr(Json::arrayValue);
        for (const auto& r : rows) {
            Json::Value j;
            j["gatewayId"] = r.gatewayId;
            j["currency"] = r.currency;
            j["batches"] = r.batches;
            j["grossMinor"] = r.grossMinor;
            j["feeMinor"] = r.feeMinor;
            j["netMinor"] = r.netMinor;
            j["txnCount"] = r.txnCount;
            arr.append(j);
        }
        Json::Value d;
        d["period"] = periodJson(window);
        d["rows"] = arr;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReportCtrl::settlement failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "reporting_unavailable", "Settlement report failed"));
    }
}

drogon::Task<drogon::HttpResponsePtr> ReportCtrl::volume(
    drogon::HttpRequestPtr req) {
    try {
        if (auto err = requirePlatform(req)) co_return *err;
        (void)requireCtx(req);
        const std::string format = req->getParameter("format");
        const reporting::ReportWindow window = windowFrom(req);
        const auto rows = co_await reporting::volumeReport(window);
        if (format == "csv") {
            co_return csvResponse(reporting::volumeReportToCsv(rows, window));
        }
        Json::Value arr(Json::arrayValue);
        for (const auto& r : rows) {
            Json::Value j;
            j["merchantId"] = r.merchantId;
            j["merchantCode"] = r.merchantCode;
            j["inflowCount"] = r.inflowCount;
            j["inflowGrossMinor"] = r.inflowGrossMinor;
            j["payoutCount"] = r.payoutCount;
            j["payoutGrossMinor"] = r.payoutGrossMinor;
            arr.append(j);
        }
        Json::Value d;
        d["period"] = periodJson(window);
        d["rows"] = arr;
        co_return api::successResponse(d);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "ReportCtrl::volume failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "reporting_unavailable", "Volume report failed"));
    }
}

}  // namespace magmapay
