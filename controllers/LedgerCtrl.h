#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Ledger money-movement API (Phase 1): internal wallet-to-wallet transfers
// (incl. cross-merchant B2B) and reversals. All movements are idempotent
// double-entry postings (FR-3, FR-6).
class LedgerCtrl : public drogon::HttpController<LedgerCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(LedgerCtrl::transfer, "/v1/ledger/transfers", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(LedgerCtrl::reverse, "/v1/ledger/reversals", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> transfer(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> reverse(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
