#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Merchant onboarding/lifecycle (Phase 1, FR-2). Platform-operator realm
// only for create/list/status; merchants may read their own record.
class MerchantCtrl : public drogon::HttpController<MerchantCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(MerchantCtrl::create, "/v1/merchants", drogon::Post, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantCtrl::get, "/v1/merchants/{1}", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantCtrl::list, "/v1/merchants", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantCtrl::updateStatus, "/v1/merchants/{1}/status",
                  drogon::Patch, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantCtrl::getLimits, "/v1/merchants/{1}/limits",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantCtrl::upsertLimit, "/v1/merchants/{1}/limits",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> create(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> get(drogon::HttpRequestPtr req,
                                              std::string merchantId);
    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> updateStatus(drogon::HttpRequestPtr req,
                                                      std::string merchantId);
    drogon::Task<drogon::HttpResponsePtr> getLimits(drogon::HttpRequestPtr req,
                                                    std::string merchantId);
    drogon::Task<drogon::HttpResponsePtr> upsertLimit(
        drogon::HttpRequestPtr req, std::string merchantId);
};

}  // namespace magmapay
