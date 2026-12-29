#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Settlement policies + batches (Phase 6, FR-7.4/7.7/7.8): effective-dated
// policy CRUD (platform), the batch engine trigger, and tenant-scoped
// batch reads.
class SettlementCtrl : public drogon::HttpController<SettlementCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(SettlementCtrl::listPolicies, "/v1/settlement-policies",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(SettlementCtrl::effectivePolicy,
                  "/v1/settlement-policies/effective", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(SettlementCtrl::createPolicy, "/v1/settlement-policies",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(SettlementCtrl::updatePolicy, "/v1/settlement-policies/{1}",
                  drogon::Patch, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(SettlementCtrl::listBatches, "/v1/settlements", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(SettlementCtrl::evaluate, "/v1/settlements/evaluate",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(SettlementCtrl::getBatch, "/v1/settlements/{1}", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> listPolicies(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> effectivePolicy(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> createPolicy(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> updatePolicy(
        drogon::HttpRequestPtr req, std::string policyId);
    drogon::Task<drogon::HttpResponsePtr> listBatches(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> evaluate(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> getBatch(drogon::HttpRequestPtr req,
                                                   std::string batchId);
};

}  // namespace magmapay
