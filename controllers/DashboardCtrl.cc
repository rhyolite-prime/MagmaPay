#include "DashboardCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/portal/DashboardService.h"
#include <drogon/drogon.h>

namespace magmapay {

drogon::Task<drogon::HttpResponsePtr> DashboardCtrl::summary(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        const std::string merchantId = req->getParameter("merchant_id");
        co_return api::successResponse(
            co_await portal::dashboardSummary(ctx, merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "DashboardCtrl::summary failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "ledger_unavailable", "Dashboard unavailable"));
    }
}

}  // namespace magmapay
