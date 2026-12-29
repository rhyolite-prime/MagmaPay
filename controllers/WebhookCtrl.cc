#include "WebhookCtrl.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/payments/PaymentService.h"
#include "../core/payments/PayoutService.h"
#include "../gateways/registry/GatewayRegistry.h"
#include <drogon/drogon.h>

namespace magmapay {
namespace {

// Signature header candidates, in preference order. Providers differ:
// Paystack x-paystack-signature, Flutterwave verif-hash /
// Flutterwave-Signature, MTN/Hubtel callback-secret style headers, mock.
const char* const kSignatureHeaders[] = {
    "x-paystack-signature", "verif-hash",        "flutterwave-signature",
    "x-webhook-signature",  "x-callback-secret", "x-mock-signature",
    "x-signature",
};

std::string captureSignature(const drogon::HttpRequestPtr& req) {
    for (const char* name : kSignatureHeaders) {
        std::string value = req->getHeader(name);
        if (!value.empty()) return value;
    }
    return {};
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> WebhookCtrl::receive(
    drogon::HttpRequestPtr req, std::string gatewayId) {
    try {
        auto adapter = gateway::GatewayRegistry::instance().get(gatewayId);
        if (!adapter) {
            throw ApiError::notFound("gateway_not_found", "Unknown gateway");
        }
        gateway::WebhookPayload payload;
        payload.raw_body = req->getBody();
        payload.signature_header = captureSignature(req);
        if (!adapter->verifyWebhook(payload)) {
            LOG_WARN << "WebhookCtrl: signature verification failed for gateway "
                     << gatewayId;
            throw ApiError::unauthorized("invalid_signature",
                                         "Webhook signature verification failed");
        }
        auto parsed = adapter->parseWebhook(payload.raw_body,
                                            payload.signature_header);
        auto applied =
            co_await payments::applyWebhookOutcome(gatewayId, parsed);
        if (!applied.applied && applied.reason == "transaction_not_found") {
            // Not an inflow: try the payout book (Phase 4, FR-5.6). A
            // payout matched by rail + external_ref finalizes or reverses
            // its reserve debit.
            applied = co_await payments::applyPayoutWebhook(gatewayId, parsed);
        }
        LOG_INFO << "WebhookCtrl: gateway=" << gatewayId
                 << " event=" << parsed.canonical_event
                 << " ref=" << parsed.external_ref
                 << " txn=" << applied.transaction_id
                 << " status=" << applied.status
                 << " applied=" << (applied.applied ? "true" : "false")
                 << " duplicate=" << (applied.duplicate ? "true" : "false")
                 << " reason=" << applied.reason;
        Json::Value data;
        data["received"] = true;
        data["gatewayId"] = gatewayId;
        data["transactionId"] = applied.transaction_id.empty()
                                    ? Json::nullValue
                                    : Json::Value(applied.transaction_id);
        data["status"] = applied.status;
        data["applied"] = applied.applied;
        data["duplicate"] = applied.duplicate;
        data["reason"] = applied.reason;
        co_return api::successResponse(data);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const gateway::GatewayError& e) {
        LOG_ERROR << "WebhookCtrl failed: " << e.what();
        co_return api::errorResponse(
            ApiError::badGateway(e.code(), e.what()));
    } catch (const std::exception& e) {
        LOG_ERROR << "WebhookCtrl failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "webhook_unavailable", "Webhook processing unavailable"));
    }
}

}  // namespace magmapay
