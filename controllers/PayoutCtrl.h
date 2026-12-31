#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Outflow payouts (Phase 4, FR-5.1–5.7): single + bulk creation, read and
// list. Rail payouts are reserve-debited and dispatched asynchronously by
// PayoutService::processPendingPayouts; destinationType=internal settles
// instantly over the ledger. Merchant realm is tenant-scoped by
// construction; platform operators pass merchantId.
class PayoutCtrl : public drogon::HttpController<PayoutCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(PayoutCtrl::create, "/v1/payouts", drogon::Post, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(PayoutCtrl::createBulk, "/v1/payouts/bulk", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(PayoutCtrl::get, "/v1/payouts/{1}", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(PayoutCtrl::list, "/v1/payouts", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> create(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> createBulk(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> get(drogon::HttpRequestPtr req,
                                             std::string payoutId);
    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
