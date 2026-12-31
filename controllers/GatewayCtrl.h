#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Gateway registry reads (Phase 2, FR-1.6/1.7): platform-operator realm
// only. Responses expose capabilities/fees/limits/health — never secrets.
class GatewayCtrl : public drogon::HttpController<GatewayCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(GatewayCtrl::list, "/v1/gateways", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(GatewayCtrl::get, "/v1/gateways/{1}", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> get(drogon::HttpRequestPtr req,
                                              std::string gatewayId);
};

}  // namespace magmapay
