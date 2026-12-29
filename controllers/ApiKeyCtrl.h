#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Merchant API keys (FR-8). STUB until the FR-8 phase: the routes exist so
// the portal can render the section, and return a stable 501 envelope
// rather than pretending keys were created. Real key issuance (hashed
// storage, scopes, rotation) lands with the API-key program in Phase 7.
class ApiKeyCtrl : public drogon::HttpController<ApiKeyCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ApiKeyCtrl::list, "/v1/api-keys", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ApiKeyCtrl::create, "/v1/api-keys", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> create(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
