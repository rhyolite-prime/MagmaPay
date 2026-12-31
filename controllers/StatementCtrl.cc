#include "StatementCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/portal/StatementService.h"
#include <drogon/drogon.h>

namespace magmapay {

drogon::Task<drogon::HttpResponsePtr> StatementCtrl::get(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        portal::StatementRequest input;
        input.merchantIdOverride = req->getParameter("merchant_id");
        input.currency = req->getParameter("currency");
        input.from = req->getParameter("from");
        input.to = req->getParameter("to");
        const std::string format = req->getParameter("format");
        Json::Value statement =
            co_await portal::buildStatement(ctx, std::move(input));
        if (format == "csv") {
            auto resp = drogon::HttpResponse::newHttpResponse();
            resp->setBody(portal::statementToCsv(statement));
            resp->setContentTypeCode(drogon::CT_TEXT_CSV);
            resp->setStatusCode(drogon::k200OK);
            co_return resp;
        }
        co_return api::successResponse(statement);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "StatementCtrl::get failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "ledger_unavailable", "Statement unavailable"));
    }
}

}  // namespace magmapay
