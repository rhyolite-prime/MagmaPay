#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Merchant webhook subscriptions + delivery history (FR-10, Phase 7).
// Distinct from WebhookCtrl, which is the rail-callback ingress.
class MerchantWebhookCtrl : public drogon::HttpController<MerchantWebhookCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(MerchantWebhookCtrl::createSubscription,
                  "/v1/webhook-subscriptions", drogon::Post, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantWebhookCtrl::listSubscriptions,
                  "/v1/webhook-subscriptions", drogon::Get, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantWebhookCtrl::updateSubscription,
                  "/v1/webhook-subscriptions/{1}", drogon::Patch, "AuthFilter",
                  "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantWebhookCtrl::pingSubscription,
                  "/v1/webhook-subscriptions/{1}/ping", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantWebhookCtrl::listDeliveries, "/v1/webhook-deliveries",
                  drogon::Get, "AuthFilter", "TenantFilter", "RbacFilter");
    ADD_METHOD_TO(MerchantWebhookCtrl::replayDelivery,
                  "/v1/webhook-deliveries/{1}/replay", drogon::Post,
                  "AuthFilter", "TenantFilter", "RbacFilter");
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> createSubscription(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> listSubscriptions(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> updateSubscription(
        drogon::HttpRequestPtr req, std::string subscriptionId);
    drogon::Task<drogon::HttpResponsePtr> pingSubscription(
        drogon::HttpRequestPtr req, std::string subscriptionId);
    drogon::Task<drogon::HttpResponsePtr> listDeliveries(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> replayDelivery(
        drogon::HttpRequestPtr req, std::string deliveryId);
};

}  // namespace magmapay
