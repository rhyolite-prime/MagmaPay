#include "TransactionCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/ledger/LedgerService.h"
#include <drogon/drogon.h>

namespace magmapay {
namespace {

int limitParam(const drogon::HttpRequestPtr& req) {
    try {
        const std::string v = req->getParameter("limit");
        return v.empty() ? 50 : std::stoi(v);
    } catch (...) {
        return 50;
    }
}

void requireAuthenticated(const drogon::HttpRequestPtr& req) {
    if (auth::identityFromRequest(req).subjectId.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> TransactionCtrl::list(drogon::HttpRequestPtr req) {
    try {
        requireAuthenticated(req);
        const auto ctx = auth::identityFromRequest(req);
        co_return api::successResponse(co_await ledger::listTransactions(
            ctx, req->getParameter("merchant_id"), req->getParameter("status"),
            req->getParameter("type"), limitParam(req),
            req->getParameter("cursor_ts"), req->getParameter("cursor_id")));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "TransactionCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "ledger_unavailable", "Ledger service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> TransactionCtrl::get(
    drogon::HttpRequestPtr req, std::string transactionId) {
    try {
        requireAuthenticated(req);
        const auto ctx = auth::identityFromRequest(req);
        co_return api::successResponse(
            co_await ledger::getTransaction(ctx, transactionId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "TransactionCtrl::get failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "ledger_unavailable", "Ledger service unavailable"));
    }
}

}  // namespace magmapay
