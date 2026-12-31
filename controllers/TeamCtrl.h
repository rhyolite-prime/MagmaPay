#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Merchant team management (Phase 5, FR-9.9): list/invite/update members
// and reset a member's TOTP enrollment. Merchant-admin or platform only.
class TeamCtrl : public drogon::HttpController<TeamCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(TeamCtrl::list, "/v1/team", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(TeamCtrl::create, "/v1/team", drogon::Post, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(TeamCtrl::update, "/v1/team/{1}", drogon::Patch, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(TeamCtrl::resetTotp, "/v1/team/{1}/reset-totp", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> create(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> update(
        drogon::HttpRequestPtr req, std::string userId);
    drogon::Task<drogon::HttpResponsePtr> resetTotp(
        drogon::HttpRequestPtr req, std::string userId);
};

}  // namespace magmapay
