#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Transaction reads (Phase 1, FR-3.6): tenant-scoped, keyset-paginated list
// by (created_at, id); cross-tenant access fails closed as 404.
class TransactionCtrl : public drogon::HttpController<TransactionCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(TransactionCtrl::list, "/v1/transactions", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(TransactionCtrl::get, "/v1/transactions/{1}", drogon::Get,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> get(drogon::HttpRequestPtr req,
                                              std::string transactionId);
};

}  // namespace magmapay
