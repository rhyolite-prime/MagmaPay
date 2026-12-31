#pragma once

#include <drogon/HttpController.h>

namespace magmapay {

// Rail webhook ingress (Phase 3, FR-1.10/FR-10.2): POST /webhooks/{gatewayId}
// is deliberately UNAUTHENTICATED — authenticity comes from the per-rail
// signature checked by the adapter (fail-closed), after which the parsed
// outcome is applied idempotently to the payment transaction.
class WebhookCtrl : public drogon::HttpController<WebhookCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(WebhookCtrl::receive, "/webhooks/{1}", drogon::Post);
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> receive(drogon::HttpRequestPtr req,
                                                  std::string gatewayId);
};

}  // namespace magmapay
