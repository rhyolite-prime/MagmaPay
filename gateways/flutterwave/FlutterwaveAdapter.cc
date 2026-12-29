#include "FlutterwaveAdapter.h"
#include <drogon/HttpClient.h>
#include <drogon/HttpRequest.h>
#include <json/json.h>
#include <openssl/hmac.h>
#include <iomanip>
#include <sstream>

namespace magmapay::gateway {

void FlutterwaveAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
    secret_key_ = resolveSecret(cfg_.credential_ref);
    // TODO: validate config; register health check (FR-1.7).
}

InflowResult FlutterwaveAdapter::initiateInflow(const InflowRequest& req) {
    InflowResult out;
    out.external_ref = req.idempotency_key;
    // TODO: build JSON { tx_ref, amount, currency:"GHS", redirect_url,
    //        customer{email}, payment_options, meta }
    // POST kBaseUrl+kPayments (or kChargesMmo for GH MoMo) with Bearer auth;
    // parse "data.link" -> out.instruction; status Pending.
    return out;
}

PayoutResult FlutterwaveAdapter::initiatePayout(const PayoutRequest& req) {
    PayoutResult out;
    out.external_ref = req.idempotency_key;
    // TODO: POST kBaseUrl+kTransfers { account_bank/account_number or mobile,
    //        amount, currency:"GHS", tx_ref, full_name }
    // parse "data.id"/"data.account_number" -> external_ref; status Pending.
    return out;
}

StatusResult FlutterwaveAdapter::checkStatus(const std::string& external_ref) {
    StatusResult out;
    out.external_ref = external_ref;
    // TODO: GET kBaseUrl + kVerifyPrefix + external_ref + kVerifySuffix;
    //       map status "successful"->Success, "failed"->Failed, else Pending.
    return out;
}

bool FlutterwaveAdapter::verifyWebhook(const WebhookPayload& p) const {
    // Preferred: HMAC-SHA256(raw_body, secret) == signature_header.
    // Legacy: header "verif-hash" equals the configured secret.
    if (!p.signature_header.empty())
        return hmacSha256(p.raw_body, secret_key_) == p.signature_header;
    return false;  // TODO: also accept verif-hash equality if BoG/Flutterwave config sets it
}

WebhookPayload FlutterwaveAdapter::parseWebhook(const std::string& raw_body,
                                                const std::string& sig) {
    WebhookPayload p;
    p.raw_body = raw_body;
    p.signature_header = sig;
    // TODO: jsoncpp parse; read "event" + "data.status"/"data.tx_ref";
    //       map to canonical_event + status_hint + external_ref.
    return p;
}

std::string FlutterwaveAdapter::hmacSha256(const std::string& body,
                                           const std::string& key) const {
    // TODO: OpenSSL HMAC-SHA256; return hex. Shown for intent only.
    unsigned char buf[EVP_MAX_MD_SIZE];
    unsigned int len = 0;
    HMAC(EVP_sha256(), key.data(), (int)key.size(),
         reinterpret_cast<const unsigned char*>(body.data()), body.size(),
         buf, &len);
    std::ostringstream os;
    for (unsigned i = 0; i < len; ++i)
        os << std::hex << std::setfill('0') << std::setw(2) << (int)buf[i];
    return os.str();
}

}  // namespace magmapay::gateway
