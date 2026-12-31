#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// BoG regulatory returns (FR-16.5, Phase 8): versioned definitions,
// generation with immutable snapshots/checksums, maker-checker approval,
// submission and acknowledgement tracking.
class ReturnsCtrl : public drogon::HttpController<ReturnsCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ReturnsCtrl::listDefinitions, "/v1/admin/returns/definitions",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::createDefinition,
                  "/v1/admin/returns/definitions", drogon::Post, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::listReturns, "/v1/admin/returns", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::generate, "/v1/admin/returns/generate",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::get, "/v1/admin/returns/{1}", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::check, "/v1/admin/returns/{1}/check",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::submit, "/v1/admin/returns/{1}/submit",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::acknowledge,
                  "/v1/admin/returns/{1}/acknowledge", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::reject, "/v1/admin/returns/{1}/reject",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReturnsCtrl::exportReturn, "/v1/admin/returns/{1}/export",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> listDefinitions(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> createDefinition(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> listReturns(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> generate(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> get(drogon::HttpRequestPtr req,
                                             std::string returnId);
    drogon::Task<drogon::HttpResponsePtr> check(drogon::HttpRequestPtr req,
                                                std::string returnId);
    drogon::Task<drogon::HttpResponsePtr> submit(drogon::HttpRequestPtr req,
                                                 std::string returnId);
    drogon::Task<drogon::HttpResponsePtr> acknowledge(
        drogon::HttpRequestPtr req, std::string returnId);
    drogon::Task<drogon::HttpResponsePtr> reject(drogon::HttpRequestPtr req,
                                                 std::string returnId);
    drogon::Task<drogon::HttpResponsePtr> exportReturn(
        drogon::HttpRequestPtr req, std::string returnId);
};

}  // namespace magmapay
