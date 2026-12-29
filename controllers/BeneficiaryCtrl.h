#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Saved payout destinations (Phase 4, FR-5.2): CRUD under /v1/beneficiaries.
// Merchant realm is tenant-scoped by construction; platform operators may
// pass merchantId. DELETE soft-disables (payouts to it are then rejected).
class BeneficiaryCtrl : public drogon::HttpController<BeneficiaryCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(BeneficiaryCtrl::create, "/v1/beneficiaries", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(BeneficiaryCtrl::list, "/v1/beneficiaries", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(BeneficiaryCtrl::get, "/v1/beneficiaries/{1}", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(BeneficiaryCtrl::disable, "/v1/beneficiaries/{1}",
                  drogon::Delete, "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> create(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> get(drogon::HttpRequestPtr req,
                                             std::string beneficiaryId);
    drogon::Task<drogon::HttpResponsePtr> disable(drogon::HttpRequestPtr req,
                                                 std::string beneficiaryId);
};

}  // namespace magmapay
