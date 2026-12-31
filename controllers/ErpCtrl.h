#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// ERP connections + export (FR-11, Phase 7): configurable Odoo /
// QuickBooks / Sage / generic connectors with merchant field mapping,
// pull sync, webhook-style push to the ERP endpoint, and one-shot
// JSON/CSV/GL exports.
class ErpCtrl : public drogon::HttpController<ErpCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(ErpCtrl::createConnection, "/v1/erp/connections",
                  drogon::Post, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ErpCtrl::listConnections, "/v1/erp/connections", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ErpCtrl::updateConnection, "/v1/erp/connections/{1}",
                  drogon::Patch, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ErpCtrl::pull, "/v1/erp/connections/{1}/sync", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ErpCtrl::push, "/v1/erp/connections/{1}/push", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(ErpCtrl::exportTxns, "/v1/erp/export", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> createConnection(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> listConnections(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> updateConnection(
        drogon::HttpRequestPtr req, std::string connectionId);
    drogon::Task<drogon::HttpResponsePtr> pull(drogon::HttpRequestPtr req,
                                               std::string connectionId);
    drogon::Task<drogon::HttpResponsePtr> push(drogon::HttpRequestPtr req,
                                               std::string connectionId);
    drogon::Task<drogon::HttpResponsePtr> exportTxns(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
