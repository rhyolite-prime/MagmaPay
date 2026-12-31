#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// FR-12 reporting (Phase 6): cash flow, fees, settlement and volume reports
// as JSON envelopes or CSV (?format=csv).
class ReportCtrl : public drogon::HttpController<ReportCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ReportCtrl::cashFlow, "/v1/reports/cash-flow", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReportCtrl::fees, "/v1/reports/fees", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReportCtrl::settlement, "/v1/reports/settlement",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReportCtrl::volume, "/v1/reports/volume", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> cashFlow(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> fees(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> settlement(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> volume(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
