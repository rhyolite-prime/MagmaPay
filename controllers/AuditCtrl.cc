#include "AuditCtrl.h"
#include "../core/audit/AuditService.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include <drogon/drogon.h>

namespace magmapay {

drogon::Task<drogon::HttpResponsePtr> AuditCtrl::list(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        audit::AuditQuery query;
        query.merchantId = req->getParameter("merchant_id");
        query.action = req->getParameter("action");
        query.entityType = req->getParameter("entity_type");
        query.entityId = req->getParameter("entity_id");
        query.from = req->getParameter("from");
        query.to = req->getParameter("to");
        query.cursorTs = req->getParameter("cursor_ts");
        query.cursorId = req->getParameter("cursor_id");
        const std::string limitText = req->getParameter("limit");
        if (!limitText.empty()) {
            try {
                query.limit = std::stoi(limitText);
            } catch (...) {
                query.limit = 50;
            }
        }
        co_return api::successResponse(
            co_await audit::listAuditLog(ctx, query));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "AuditCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "audit_unavailable", "Audit log unavailable"));
    }
}

}  // namespace magmapay
