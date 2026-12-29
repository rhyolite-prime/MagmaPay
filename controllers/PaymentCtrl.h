#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Inflow payments (Phase 3, FR-4.1–4.3): create (idempotent, routed to a
// rail), read and list. Merchant realm is tenant-scoped by construction;
// platform operators pass merchantId.
class PaymentCtrl : public drogon::HttpController<PaymentCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(PaymentCtrl::create, "/v1/payments", drogon::Post, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(PaymentCtrl::get, "/v1/payments/{1}", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(PaymentCtrl::list, "/v1/payments", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> create(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> get(drogon::HttpRequestPtr req,
                                              std::string paymentId);
    drogon::Task<drogon::HttpResponsePtr> list(drogon::HttpRequestPtr req);
};

}  // namespace magmapay
