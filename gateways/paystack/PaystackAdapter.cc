#include "PaystackAdapter.h"
#include <drogon/HttpClient.h>
#include <drogon/HttpRequest.h>
#include <json/json.h>
#include <openssl/hmac.h>
#include <iomanip>
#include <sstream>

namespace magmapay::gateway {

void PaystackAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
    secret_key_ = resolveSecret(cfg_.credential_ref);
    // TODO: validate base_url / secret present; register health check (FR-1.7).
}

InflowResult PaystackAdapter::initiateInflow(const InflowRequest& req) {
    InflowResult out;
    out.external_ref = req.idempotency_key;
    // TODO: build JSON { email, amount (=req.amount_minor, i.e. pesewas), currency:"GHS",
    //        callback_url, reference: req.idempotency_key, metadata }
    // POST kBaseUrl+kInitialize with Bearer auth; parse authorization_url.
    // On 200 -> out.instruction = authorization_url; status = Pending.
    return out;
}

PayoutResult PaystackAdapter::initiatePayout(const PayoutRequest& req) {
    PayoutResult out;
    out.external_ref = req.idempotency_key;
    // TODO: 1) POST kRecipient (type bank|mobile_money, account_details)
    //       2) POST kTransfer { source:"balance", amount, recipient, reference }
    //       parse transfer code -> external_ref; status = Pending.
    return out;
}

StatusResult PaystackAdapter::checkStatus(const std::string& external_ref) {
    StatusResult out;
    out.external_ref = external_ref;
    // TODO: GET kBaseUrl + kVerifyPrefix + external_ref; map status
    //       "success" -> Success, "failed" -> Failed, else Pending.
    return out;
}

bool PaystackAdapter::verifyWebhook(const WebhookPayload& p) const {
    // signature must equal HMAC-SHA512(raw_body, secret_key)
    return hmacSha512(p.raw_body, secret_key_) == p.signature_header;
}

WebhookPayload PaystackAdapter::parseWebhook(const std::string& raw_body,
                                             const std::string& sig) {
    WebhookPayload p;
    p.raw_body = raw_body;
    p.signature_header = sig;
    // TODO: jsoncpp parse; read event ("charge.success" etc.) and data.status/
    //       data.reference; map to canonical_event + status_hint + external_ref.
    return p;
}

std::string PaystackAdapter::hmacSha512(const std::string& body,
                                        const std::string& key) const {
    // TODO: OpenSSL HMAC-SHA512; return hex. Shown for intent only.
    unsigned char buf[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    HMAC(EVP_sha512(), key.data(), (int)key.size(),
         reinterpret_cast<const unsigned char*>(body.data()), body.size(),
         buf, &len);
    std::ostringstream os;
    for (unsigned i = 0; i < len; ++i)
        os << std::hex << std::setfill('0') << std::setw(2) << (int)buf[i];
    return os.str();
}

}  // namespace magmapay::gateway
