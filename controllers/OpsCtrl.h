#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Platform operations endpoints (Phase 9, §8.1): on-demand maintenance tick
// (partition ensure, rollup refresh, retention pruning). The same work runs
// hourly from the system tick in main.cc; this route exists for operators
// and post-incident verification. Role checks live in the service.
class OpsCtrl : public drogon::HttpController<OpsCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(OpsCtrl::runMaintenance, "/v1/admin/ops/maintenance/run",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> runMaintenance(
        drogon::HttpRequestPtr req);
};

}  // namespace magmapay
