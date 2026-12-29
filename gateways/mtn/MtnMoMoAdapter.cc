#include "MtnMoMoAdapter.h"
#include "../../core/auth/Crypto.h"
#include <json/json.h>

namespace magmapay::gateway {

void MtnMoMoAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
    if (cfg_.base_url.empty()) cfg_.base_url = kBaseUrl;
    subscription_key_ = resolveSecret(cfg_.credential_ref + ".subscription_key");
    api_user_id_ = resolveSecret(cfg_.credential_ref + ".api_user_id");
    api_key_ = resolveSecret(cfg_.credential_ref + ".api_key");
    callback_secret_ = resolveSecret(cfg_.credential_ref + ".callback_secret");
    target_environment_ = cfg_.account_id.empty() ? "mtn-ghana" : cfg_.account_id;
}

std::string MtnMoMoAdapter::newReferenceId() {
    std::string hex = crypto::randomHex(16);  // 32 hex chars
    // Version 4 (index 12 -> '4') and variant 10xx (index 16 -> 8/9/a/b).
    hex[12] = '4';
    const char variant_digit = hex[16];
    const int v = (variant_digit >= '0' && variant_digit <= '9')
                      ? variant_digit - '0'
                      : (variant_digit - 'a' + 10);
    static constexpr char kHex[] = "0123456789abcdef";
    hex[16] = kHex[(v & 0x3) | 0x8];
    return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) +
           "-" + hex.substr(16, 4) + "-" + hex.substr(20, 12);
}

CanonicalStatus MtnMoMoAdapter::mapStatus(const std::string& s) {
    if (s == "SUCCESSFUL") return CanonicalStatus::Success;
    if (s == "FAILED") return CanonicalStatus::Failed;
    if (s == "PENDING") return CanonicalStatus::Pending;
    return CanonicalStatus::Unknown;
}

drogon::Task<std::string> MtnMoMoAdapter::accessToken() {
    requireSecret(subscription_key_, "MTN subscription key");
    requireSecret(api_user_id_, "MTN api user id");
    requireSecret(api_key_, "MTN api key");
    {
        std::lock_guard lock(token_mtx_);
        if (!access_token_.empty() &&
            std::chrono::steady_clock::now() < token_expires_at_) {
            co_return access_token_;
        }
    }
    Json::Value empty_body(Json::nullValue);
    const std::vector<std::pair<std::string, std::string>> headers{
        {"Ocp-Apim-Subscription-Key", subscription_key_},
        {"Authorization",
         "Basic " + crypto::base64Encode(api_user_id_ + ":" + api_key_)},
        {"Accept", "application/json"}};
    auto resp = co_await http::callJson(cfg_, "POST", kTokenPath, &empty_body,
                                        headers);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "MTN token fetch");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    std::string token = http::jsonString(json, "access_token");
    if (token.empty()) {
        throw GatewayError("malformed_response",
                           "mtn: token response missing access_token", false,
                           resp.status);
    }
    int64_t expires_in = 3600;
    if (json.isMember("expires_in") && json["expires_in"].isNumeric()) {
        expires_in = json["expires_in"].asInt64();
    }
    {
        std::lock_guard lock(token_mtx_);
        access_token_ = token;
        // Refresh 30s early to avoid handing out a token that dies in flight.
        token_expires_at_ = std::chrono::steady_clock::now() +
                            std::chrono::seconds(expires_in > 60 ? expires_in - 30 : expires_in);
    }
    co_return token;
}

drogon::Task<http::ProviderResponse> MtnMoMoAdapter::authedCall(
    const std::string& method, const std::string& path, const Json::Value* body,
    const std::string& reference_id) {
    const std::string token = co_await accessToken();
    std::vector<std::pair<std::string, std::string>> headers{
        {"Authorization", "Bearer " + token},
        {"X-Target-Environment", target_environment_},
        {"Ocp-Apim-Subscription-Key", subscription_key_},
        {"Accept", "application/json"}};
    if (!reference_id.empty()) {
        headers.emplace_back("X-Reference-Id", reference_id);
    }
    co_return co_await http::callJson(cfg_, method, path, body, headers);
}

drogon::Task<InflowResult> MtnMoMoAdapter::initiateInflow(
    const InflowRequest& req) {
    Json::Value body;
    body["amount"] = http::minorToMajorString(req.amount_minor);
    body["currency"] = req.currency;
    body["externalId"] = req.idempotency_key;
    Json::Value payer;
    payer["partyIdType"] = "MSISDN";
    payer["partyId"] = req.customer_ref;
    body["payer"] = payer;
    body["payerMessage"] = req.description.empty() ? "MagmaPay payment"
                                                   : req.description;
    body["payeeNote"] = req.merchant_id;

    const std::string reference_id = newReferenceId();
    auto resp = co_await authedCall("POST", kRequestToPay, &body, reference_id);
    if (resp.status != 202 && (resp.status < 200 || resp.status >= 300)) {
        http::throwForStatus(cfg_.id, resp, "request-to-pay initiation");
    }
    InflowResult out;
    out.external_ref = reference_id;  // our X-Reference-Id; join key for status
    out.instruction = "MTN MoMo prompt sent to " + req.customer_ref;
    out.status = CanonicalStatus::Pending;
    co_return out;
}

drogon::Task<PayoutResult> MtnMoMoAdapter::initiatePayout(
    const PayoutRequest& /*req*/) {
    throw GatewayError(
        "unsupported_operation",
        "mtn: disbursement is a separate MTN product and is not offered by "
        "the collection adapter",
        false);
}

drogon::Task<StatusResult> MtnMoMoAdapter::checkStatus(
    const std::string& external_ref) {
    StatusResult out;
    out.external_ref = external_ref;
    const std::string path =
        std::string(kRequestToPay) + "/" + http::urlEncode(external_ref);
    auto resp = co_await authedCall("GET", path, nullptr, "");
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "request-to-pay status");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    out.status = mapStatus(http::jsonString(json, "status"));
    if (out.status == CanonicalStatus::Success) {
        const std::string amount = http::jsonString(json, "amount");
        if (!amount.empty()) {
            try {
                out.settled_amount_minor =
                    http::majorToMinor(std::stod(amount));
            } catch (...) {
                out.settled_amount_minor = 0;
            }
        }
    }
    co_return out;
}

drogon::Task<bool> MtnMoMoAdapter::probeHealth() {
    try {
        co_await accessToken();
        co_return true;
    } catch (...) {
        co_return false;
    }
}

bool MtnMoMoAdapter::verifyWebhook(const WebhookPayload& p) const {
    if (callback_secret_.empty()) return false;  // fail closed (see header)
    return crypto::constantTimeEquals(callback_secret_, p.signature_header);
}

WebhookPayload MtnMoMoAdapter::parseWebhook(const std::string& raw_body,
                                            const std::string& sig) {
    WebhookPayload p;
    p.raw_body = raw_body;
    p.signature_header = sig;
    Json::Value root;
    Json::CharReaderBuilder builder;
    const std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    if (!reader->parse(raw_body.data(), raw_body.data() + raw_body.size(), &root,
                       nullptr) ||
        !root.isObject()) {
        return p;
    }
    p.external_ref = http::jsonString(root, "externalId");
    p.status_hint = mapStatus(http::jsonString(root, "status"));
    switch (p.status_hint) {
        case CanonicalStatus::Success:
            p.canonical_event = "payment.succeeded";
            break;
        case CanonicalStatus::Failed:
            p.canonical_event = "payment.failed";
            break;
        case CanonicalStatus::Pending:
            p.canonical_event = "payment.pending";
            break;
        default:
            p.canonical_event = "payment.unknown";
            break;
    }
    return p;
}

}  // namespace magmapay::gateway
