#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Wallet balances (Phase 1, FR-3.2/3.3). Merchant realm always sees only its
// own wallets; platform realm passes ?merchant_id=.
class BalanceCtrl : public drogon::HttpController<BalanceCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(BalanceCtrl::getBalances, "/v1/balance", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> getBalances(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
