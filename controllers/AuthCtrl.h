#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Portal authentication (Phase 1): password login -> TOTP challenge ->
// JWT with mfa:true. No JWT is issued while a TOTP challenge is pending
// for accounts whose policy requires 2FA (Spec §12.1.1).
class AuthCtrl : public drogon::HttpController<AuthCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(AuthCtrl::login, "/v1/auth/login", drogon::Post);
    ADD_METHOD_TO(AuthCtrl::verifyTotp, "/v1/auth/verify-totp", drogon::Post);
    ADD_METHOD_TO(AuthCtrl::me, "/v1/auth/me", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(AuthCtrl::logout, "/v1/auth/logout", drogon::Post, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(AuthCtrl::changePassword, "/v1/auth/change-password",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(AuthCtrl::adminResetTotp, "/v1/admin/auth/reset-totp",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> login(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> verifyTotp(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> me(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> logout(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> changePassword(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> adminResetTotp(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
