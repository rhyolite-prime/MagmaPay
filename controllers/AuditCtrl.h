#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Audit trail reads (Phase 6, FR-13.1/FR-9.7): merchants see their own
// activity; platform operators see everything. Writes happen inside the
// services that perform the actions (audit::record).
class AuditCtrl : public drogon::HttpController<AuditCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AuditCtrl::list, "/v1/audit-log", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
