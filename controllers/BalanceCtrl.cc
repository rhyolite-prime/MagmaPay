#include "BalanceCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/ledger/LedgerService.h"
#include <drogon/drogon.h>

namespace magmapay {

drogon::Task<drogon::HttpResponsePtr> BalanceCtrl::getBalances(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized", "Authentication required");
        }
        const std::string merchantId = req->getParameter("merchant_id");
        co_return api::successResponse(
            co_await ledger::walletBalances(ctx, merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "BalanceCtrl::getBalances failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "ledger_unavailable", "Ledger service unavailable"));
    }
}

}  // namespace magmapay
