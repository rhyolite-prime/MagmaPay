#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Reconciliation (Phase 6, FR-7.1/7.2/7.3/7.5): statement ingestion,
// auto-matching, break workflow and per-gateway reports.
class ReconciliationCtrl : public drogon::HttpController<ReconciliationCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ReconciliationCtrl::ingest, "/v1/reconciliation/statements",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReconciliationCtrl::match,
                  "/v1/reconciliation/statements/{1}/match", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReconciliationCtrl::listStatements,
                  "/v1/reconciliation/statements", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReconciliationCtrl::listBreaks, "/v1/reconciliation/breaks",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReconciliationCtrl::resolveBreak,
                  "/v1/reconciliation/breaks/{1}", drogon::Patch, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ReconciliationCtrl::report, "/v1/reconciliation/report",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> ingest(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> match(drogon::HttpRequestPtr req,
                                                std::string statementId);
    drogon::Task<drogon::HttpResponsePtr> listStatements(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> listBreaks(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> resolveBreak(
        drogon::HttpRequestPtr req, std::string breakId);
    drogon::Task<drogon::HttpResponsePtr> report(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
