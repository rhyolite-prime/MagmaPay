#include "HubtelAdapter.h"
#include "../../core/auth/Crypto.h"
#include <algorithm>
#include <cctype>
#include <json/json.h>

namespace magmapay::gateway {
namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string toHex(const std::string& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : bytes) {
        out.push_back(kHex[c >> 4]);
        out.push_back(kHex[c & 0x0f]);
    }
    return out;
}

}  // namespace

void HubtelAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
    if (cfg_.base_url.empty()) cfg_.base_url = kBaseUrl;
    client_id_ = resolveSecret(cfg_.credential_ref + ".client_id");
    client_secret_ = resolveSecret(cfg_.credential_ref + ".client_secret");
    callback_secret_ = resolveSecret(cfg_.credential_ref + ".callback_secret");
    merchant_account_ = cfg_.account_id.empty()
                            ? resolveSecret(cfg_.credential_ref + ".merchant_account")
                            : cfg_.account_id;
}

drogon::Task<bool> HubtelAdapter::probeHealth() {
    co_return !client_id_.empty() && !client_secret_.empty() &&
           !merchant_account_.empty();
}

std::string HubtelAdapter::basicAuthFor(const std::string& client_id,
                                        const std::string& client_secret) {
    return "Basic " + crypto::base64Encode(client_id + ":" + client_secret);
}

std::string HubtelAdapter::channelForMsisdn(const std::string& msisdn) {
    std::string digits;
    for (char c : msisdn) {
        if (c >= '0' && c <= '9') digits.push_back(c);
    }
    // Normalise +233 / 233 international forms to national 0-prefixed.
    if (digits.rfind("233", 0) == 0 && digits.size() == 12) {
        digits = "0" + digits.substr(3);
    }
    if (digits.size() < 3 || digits[0] != '0') return "";
    const std::string prefix = digits.substr(0, 3);
    if (prefix == "020" || prefix == "050") return "vodafone";
    if (prefix == "026" || prefix == "027" || prefix == "056" || prefix == "057")
        return "airteltigo";
    if (prefix == "024" || prefix == "025" || prefix == "029" || prefix == "053" ||
        prefix == "054" || prefix == "055" || prefix == "059")
        return "mtn";
    return "";
}

CanonicalStatus HubtelAdapter::mapStatus(const std::string& s) {
    const std::string v = lower(s);
    if (v.find("success") != std::string::npos) return CanonicalStatus::Success;
    if (v.find("fail") != std::string::npos) return CanonicalStatus::Failed;
    if (v.find("pending") != std::string::npos || v.find("processing") != std::string::npos)
        return CanonicalStatus::Pending;
    if (v.find("reversed") != std::string::npos) return CanonicalStatus::Reversed;
    return CanonicalStatus::Unknown;
}

std::string HubtelAdapter::pathWithAccount(const char* pattern) const {
    std::string path = pattern;
    const std::string token = "{acc}";
    std::size_t pos = 0;
    while ((pos = path.find(token, pos)) != std::string::npos) {
        path.replace(pos, token.size(), http::urlEncode(merchant_account_));
        pos += merchant_account_.size();
    }
    return path;
}

drogon::Task<http::ProviderResponse> HubtelAdapter::call(
    const std::string& method, const std::string& path, const Json::Value* body) {
    requireSecret(client_id_, "Hubtel client_id " +
                                  std::string("(credential_ref=") +
                                  cfg_.credential_ref + ".client_id)");
    requireSecret(client_secret_, "Hubtel client_secret");
    requireSecret(merchant_account_, "Hubtel merchant account (account_id)");
    const std::vector<std::pair<std::string, std::string>> headers{
        {"Authorization", basicAuthFor(client_id_, client_secret_)},
        {"Accept", "application/json"}};
    co_return co_await http::callJson(cfg_, method, path, body, headers);
}

namespace {

std::string requireChannel(const std::string& network, const std::string& msisdn) {
    if (!network.empty()) return network;
    std::string channel = HubtelAdapter::channelForMsisdn(msisdn);
    if (channel.empty()) {
        throw GatewayError(
            "invalid_request",
            "hubtel: cannot derive channel from MSISDN; pass network explicitly",
            false);
    }
    return channel;
}

}  // namespace

drogon::Task<InflowResult> HubtelAdapter::initiateInflow(
    const InflowRequest& req) {
    Json::Value body;
    body["CustomerName"] = req.description.empty() ? req.customer_ref : req.description;
    body["CustomerMsisdn"] = req.customer_ref;
    body["Channel"] = requireChannel(req.network, req.customer_ref);
    body["Amount"] = req.amount_minor / 100.0;  // major units
    body["PrimaryCallbackUrl"] = req.callback_url;
    body["ClientReference"] = req.idempotency_key;
    if (!req.description.empty()) body["Description"] = req.description;

    auto resp = co_await call("POST", pathWithAccount(kRecvMmo), &body);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "receive money initiation");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    const std::string response_code = http::jsonString(json, "ResponseCode");
    if (!response_code.empty() && response_code != "0000") {
        throw GatewayError("provider_rejected",
                           "hubtel: receive rejected code=" + response_code + " " +
                               http::jsonString(json, "Message"),
                           false, resp.status, response_code);
    }
    InflowResult out;
    out.external_ref = req.idempotency_key;
    out.status = CanonicalStatus::Pending;
    if (json.isMember("Data") && json["Data"].isObject()) {
        const std::string txn = http::jsonString(json["Data"], "TransactionId");
        if (!txn.empty()) out.external_ref = txn;
    }
    co_return out;
}

drogon::Task<PayoutResult> HubtelAdapter::initiatePayout(
    const PayoutRequest& req) {
    if (req.destination_type != "wallet") {
        throw GatewayError("unsupported_operation",
                           "hubtel: payout supports mobile-money wallets only", false);
    }
    Json::Value body;
    body["RecipientName"] = req.beneficiary_name;
    body["RecipientMsisdn"] = req.destination_ref;
    body["Channel"] = requireChannel(req.network, req.destination_ref);
    body["Amount"] = req.amount_minor / 100.0;  // major units
    body["PrimaryCallbackUrl"] = req.callback_url;
    body["ClientReference"] = req.idempotency_key;
    if (!req.description.empty()) body["Description"] = req.description;

    auto resp = co_await call("POST", pathWithAccount(kSendMmo), &body);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "send money initiation");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    const std::string response_code = http::jsonString(json, "ResponseCode");
    if (!response_code.empty() && response_code != "0000") {
        throw GatewayError("provider_rejected",
                           "hubtel: send rejected code=" + response_code + " " +
                               http::jsonString(json, "Message"),
                           false, resp.status, response_code);
    }
    PayoutResult out;
    out.external_ref = req.idempotency_key;
    out.status = CanonicalStatus::Pending;
    if (json.isMember("Data") && json["Data"].isObject()) {
        const std::string txn = http::jsonString(json["Data"], "TransactionId");
        if (!txn.empty()) out.external_ref = txn;
    }
    co_return out;
}

drogon::Task<StatusResult> HubtelAdapter::checkStatus(
    const std::string& external_ref) {
    StatusResult out;
    out.external_ref = external_ref;
    const std::string path = pathWithAccount(kTxnStatus) + http::urlEncode(external_ref);
    auto resp = co_await call("GET", path, nullptr);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "transaction status");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    if (json.isMember("Data") && json["Data"].isObject()) {
        out.status = mapStatus(http::jsonString(json["Data"], "Status"));
        if (out.status == CanonicalStatus::Success &&
            json["Data"].isMember("Amount") && json["Data"]["Amount"].isNumeric()) {
            out.settled_amount_minor =
                http::majorToMinor(json["Data"]["Amount"].asDouble());
        }
    }
    co_return out;
}

bool HubtelAdapter::verifyWebhook(const WebhookPayload& p) const {
    if (callback_secret_.empty()) return false;  // fail closed (see header)
    const std::string expected =
        toHex(crypto::hmacSha256(callback_secret_, p.raw_body));
    return crypto::constantTimeEquals(expected, p.signature_header);
}

WebhookPayload HubtelAdapter::parseWebhook(const std::string& raw_body,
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
    // Hubtel callbacks carry top-level fields (and sometimes a Data wrapper).
    const Json::Value* data = &root;
    if (root.isMember("Data") && root["Data"].isObject()) data = &root["Data"];
    p.external_ref = http::jsonString(*data, "TransactionId");
    if (p.external_ref.empty()) p.external_ref = http::jsonString(*data, "ClientReference");
    p.status_hint = mapStatus(http::jsonString(*data, "Status"));
    switch (p.status_hint) {
        case CanonicalStatus::Success:
            p.canonical_event = "payment.succeeded";
            break;
        case CanonicalStatus::Failed:
            p.canonical_event = "payment.failed";
            break;
        case CanonicalStatus::Reversed:
            p.canonical_event = "payment.reversed";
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
