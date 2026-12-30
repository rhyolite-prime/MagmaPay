#include "OpsCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/ops/MaintenanceService.h"
#include <drogon/drogon.h>

namespace magmapay {

drogon::Task<drogon::HttpResponsePtr> OpsCtrl::runMaintenance(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await ops::runMaintenanceTick(ctx, ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "OpsCtrl::runMaintenance failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "ops_unavailable", "Operations service unavailable"));
    }
}

}  // namespace magmapay
