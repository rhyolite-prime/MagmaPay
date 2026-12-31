#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Merchant API keys (FR-8, Phase 7): full lifecycle — create (secret shown
// once), list (prefix + last-4 only), revoke, rotate. Management requires a
// portal JWT (merchant admin / platform operator); API-key actors are
// denied in RbacFilter. Sensitive actions require step-up TOTP when the
// acting user is enrolled (Spec §12.1).
class ApiKeyCtrl : public drogon::HttpController<ApiKeyCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ApiKeyCtrl::list, "/v1/api-keys", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ApiKeyCtrl::create, "/v1/api-keys", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ApiKeyCtrl::revoke, "/v1/api-keys/{1}", drogon::Delete,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ApiKeyCtrl::rotate, "/v1/api-keys/{1}/rotate", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> create(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> revoke(drogon::HttpRequestPtr req,
                                                 std::string keyId);
    drogon::Task<drogon::HttpResponsePtr> rotate(drogon::HttpRequestPtr req,
                                                 std::string keyId);
};

}  // namespace magmapay
