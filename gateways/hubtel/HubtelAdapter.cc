#include "HubtelAdapter.h"
#include <drogon/HttpClient.h>
#include <drogon/HttpRequest.h>
#include <json/json.h>
#include <sstream>

namespace magmapay::gateway {

void HubtelAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
    // Hubtel uses Basic auth: resolve client id/secret from the secret store.
    client_id_ = resolveSecret(cfg_.credential_ref + ".client_id");
    client_secret_ = resolveSecret(cfg_.credential_ref + ".client_secret");
    merchant_account_ = cfg_.credential_ref;  // TODO: store merchantAccNo in config
    // TODO: validate; register health check (FR-1.7).
}

InflowResult HubtelAdapter::initiateInflow(const InflowRequest& req) {
    InflowResult out;
    out.external_ref = req.idempotency_key;
    // TODO: POST {base}/receive/mobilemoney (substitute {acc}=merchant_account_)
    //       body { CustomerName, CustomerMsisdn, Channel:"mtn"/"vodafone"/...,
    //              Amount, PrimaryCallbackUrl, ClientReference:req.idempotency_key }
    //       parse "Data.ResponseCode"/"Data.TransactionId" -> external_ref.
    return out;
}

PayoutResult HubtelAdapter::initiatePayout(const PayoutRequest& req) {
    PayoutResult out;
    out.external_ref = req.idempotency_key;
    // TODO: POST {base}/send/mobilemoney
    //       body { RecipientName, RecipientMsisdn, Channel, Amount,
    //              PrimaryCallbackUrl, ClientReference:req.idempotency_key }
    //       parse transaction id -> external_ref; status Pending.
    return out;
}

StatusResult HubtelAdapter::checkStatus(const std::string& external_ref) {
    StatusResult out;
    out.external_ref = external_ref;
    // TODO: GET {base}/transactions/{external_ref}; map ResponseCode
    //       "0000"->Success, failed codes->Failed, pending->Pending.
    return out;
}

bool HubtelAdapter::verifyWebhook(const WebhookPayload& p) const {
    // TODO: Hubtel signs callbacks with a shared secret / HMAC per its docs.
    // For this stub, require a non-empty signature; replace with real verify.
    return !p.signature_header.empty();
}

WebhookPayload HubtelAdapter::parseWebhook(const std::string& raw_body,
                                           const std::string& sig) {
    WebhookPayload p;
    p.raw_body = raw_body;
    p.signature_header = sig;
    // TODO: jsoncpp parse; read ResponseCode/TransactionId/Status;
    //       map to canonical_event + status_hint + external_ref.
    return p;
}

std::string HubtelAdapter::basicAuthHeader() const {
    // TODO: base64(client_id_ + ":" + client_secret_); returned as
    //       "Basic <token>". Shown for intent only.
    return "Basic <token>";
}

}  // namespace magmapay::gateway
