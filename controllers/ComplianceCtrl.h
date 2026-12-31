#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Compliance endpoints (Phase 8, FR-16): KYC lifecycle, sanctions/PEP
// screening administration, compliance alerts, SAR/STR cases, monitoring
// rules, data-subject erasure, audit retention and the platform ops
// summary. JWT actors governed by service-level role checks; API keys are
// default-denied by RbacFilter (none of these paths are in the scope map).
class ComplianceCtrl : public drogon::HttpController<ComplianceCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ComplianceCtrl::kycSummary, "/v1/compliance/kyc",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::addDocument, "/v1/compliance/kyc/documents",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::listDocuments,
                  "/v1/compliance/kyc/documents", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::reviewDocument,
                  "/v1/compliance/kyc/documents/{1}/review", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::submitKyc, "/v1/compliance/kyc/submit",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::reviewKyc, "/v1/compliance/kyc/review",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::recordConsent, "/v1/compliance/consent",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::listAlerts, "/v1/compliance/alerts",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::updateAlert, "/v1/compliance/alerts/{1}",
                  drogon::Patch, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::listEntries,
                  "/v1/admin/compliance/screening-lists", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::addEntry,
                  "/v1/admin/compliance/screening-lists", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::updateEntry,
                  "/v1/admin/compliance/screening-lists/{1}", drogon::Patch,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::runScreening, "/v1/admin/compliance/screen",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::listRules, "/v1/admin/compliance/rules",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::updateRule,
                  "/v1/admin/compliance/rules/{1}", drogon::Patch,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::evaluate, "/v1/admin/compliance/evaluate",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::createSar, "/v1/admin/compliance/sar",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::listSar, "/v1/admin/compliance/sar",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::getSar, "/v1/admin/compliance/sar/{1}",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::approveSar,
                  "/v1/admin/compliance/sar/{1}/approve", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::rejectSar,
                  "/v1/admin/compliance/sar/{1}/reject", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::fileSar,
                  "/v1/admin/compliance/sar/{1}/file", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::exportSar,
                  "/v1/admin/compliance/sar/{1}/export", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::erasure, "/v1/admin/compliance/erasure",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::runRetention,
                  "/v1/admin/compliance/audit-retention/run", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ComplianceCtrl::opsSummary, "/v1/admin/ops-summary",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> kycSummary(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> addDocument(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> listDocuments(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> reviewDocument(
        drogon::HttpRequestPtr req, std::string documentId);
    drogon::Task<drogon::HttpResponsePtr> submitKyc(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> reviewKyc(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> recordConsent(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> listAlerts(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> updateAlert(
        drogon::HttpRequestPtr req, std::string alertId);
    drogon::Task<drogon::HttpResponsePtr> listEntries(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> addEntry(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> updateEntry(
        drogon::HttpRequestPtr req, std::string entryId);
    drogon::Task<drogon::HttpResponsePtr> runScreening(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> listRules(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> updateRule(
        drogon::HttpRequestPtr req, std::string code);
    drogon::Task<drogon::HttpResponsePtr> evaluate(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> createSar(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> listSar(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> getSar(drogon::HttpRequestPtr req,
                                                 std::string caseId);
    drogon::Task<drogon::HttpResponsePtr> approveSar(
        drogon::HttpRequestPtr req, std::string caseId);
    drogon::Task<drogon::HttpResponsePtr> rejectSar(drogon::HttpRequestPtr req,
                                                    std::string caseId);
    drogon::Task<drogon::HttpResponsePtr> fileSar(drogon::HttpRequestPtr req,
                                                  std::string caseId);
    drogon::Task<drogon::HttpResponsePtr> exportSar(
        drogon::HttpRequestPtr req, std::string caseId);
    drogon::Task<drogon::HttpResponsePtr> erasure(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> runRetention(
        drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> opsSummary(
        drogon::HttpRequestPtr req);
};

}  // namespace magmapay
