#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Merchant dashboard aggregate (Phase 5, FR-9.1): GET /v1/dashboard/summary.
class DashboardCtrl : public drogon::HttpController<DashboardCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(DashboardCtrl::summary, "/v1/dashboard/summary", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> summary(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
