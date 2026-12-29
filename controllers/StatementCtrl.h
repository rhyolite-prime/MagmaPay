#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Account statements (Phase 5, FR-9.6): GET /v1/statements returns the JSON
// envelope, or text/csv when ?format=csv (statementToCsv rendering).
class StatementCtrl : public drogon::HttpController<StatementCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(StatementCtrl::get, "/v1/statements", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> get(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
