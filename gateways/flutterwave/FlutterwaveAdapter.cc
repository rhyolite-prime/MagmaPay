#include "FlutterwaveAdapter.h"
#include "../../core/auth/Crypto.h"
#include <json/json.h>

namespace magmapay::gateway {

void FlutterwaveAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
    if (cfg_.base_url.empty()) cfg_.base_url = kBaseUrl;
    secret_key_ = resolveSecret(cfg_.credential_ref);
}

drogon::Task<http::ProviderResponse> FlutterwaveAdapter::call(
    const std::string& method, const std::string& path, const Json::Value* body) {
    requireSecret(secret_key_, "Flutterwave secret key " +
                                   std::string("(credential_ref=") +
                                   cfg_.credential_ref + ")");
    const std::vector<std::pair<std::string, std::string>> headers{
        {"Authorization", "Bearer " + secret_key_},
        {"Accept", "application/json"}};
    co_return co_await http::callJson(cfg_, method, path, body, headers);
}

CanonicalStatus FlutterwaveAdapter::mapStatus(const std::string& s) {
    if (s == "successful") return CanonicalStatus::Success;
    if (s == "failed") return CanonicalStatus::Failed;
    if (s == "pending" || s == "NEW" || s == "queued") return CanonicalStatus::Pending;
    return CanonicalStatus::Unknown;
}

drogon::Task<InflowResult> FlutterwaveAdapter::initiateInflow(
    const InflowRequest& req) {
    Json::Value body;
    body["tx_ref"] = req.idempotency_key;
    body["amount"] = req.amount_minor / 100.0;  // major units
    body["currency"] = req.currency;
    body["redirect_url"] = req.redirect_url.empty() ? req.callback_url
                                                    : req.redirect_url;
    Json::Value customer;
    if (req.customer_ref.find('@') != std::string::npos) {
        customer["email"] = req.customer_ref;
    } else {
        // Hosted payments require an email; phone-only payers go through the
        // charges?type=mobilemoneyghana flow in a later iteration.
        throw GatewayError(
            "invalid_request",
            "flutterwave: customer_ref must be an email for hosted-link inflow",
            false);
    }
    customer["phone_number"] = req.customer_ref;
    body["customer"] = customer;
    body["payment_options"] = "mobilemoneyghana,card";
    Json::Value meta;
    meta["merchant_id"] = req.merchant_id;
    meta["idempotency_key"] = req.idempotency_key;
    body["meta"] = meta;
    if (!req.description.empty()) body["narration"] = req.description;

    auto resp = co_await call("POST", kPayments, &body);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "payment initiation");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    InflowResult out;
    out.external_ref = req.idempotency_key;  // tx_ref correlates verify/webhook
    out.status = CanonicalStatus::Pending;
    if (json.isMember("data") && json["data"].isObject()) {
        out.instruction = http::jsonString(json["data"], "link");
    }
    co_return out;
}

drogon::Task<PayoutResult> FlutterwaveAdapter::initiatePayout(
    const PayoutRequest& req) {
    Json::Value body;
    body["amount"] = req.amount_minor / 100.0;  // major units
    body["currency"] = req.currency;
    body["reference"] = req.idempotency_key;
    body["account_number"] = req.destination_ref;
    if (req.destination_type == "wallet") {
        const std::string bank = req.network.empty() ? req.bank_code : req.network;
        if (bank.empty()) {
            throw GatewayError(
                "invalid_request",
                "flutterwave: wallet payout requires network (e.g. MTN) as account_bank",
                false);
        }
        body["account_bank"] = bank;
    } else {
        if (req.bank_code.empty()) {
            throw GatewayError("invalid_request",
                               "flutterwave: bank payout requires bank_code", false);
        }
        body["account_bank"] = req.bank_code;
    }
    if (!req.beneficiary_name.empty()) body["beneficiary_name"] = req.beneficiary_name;
    body["narration"] = req.description.empty() ? req.idempotency_key : req.description;

    auto resp = co_await call("POST", kTransfers, &body);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "transfer initiation");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    PayoutResult out;
    out.status = CanonicalStatus::Pending;
    out.external_ref = req.idempotency_key;
    if (json.isMember("data") && json["data"].isObject()) {
        const auto& data = json["data"];
        if (data.isMember("id") && data["id"].isNumeric()) {
            out.external_ref = std::to_string(data["id"].asInt64());
        }
        out.status = mapStatus(http::jsonString(data, "status"));
        if (out.status == CanonicalStatus::Unknown) {
            out.status = CanonicalStatus::Pending;
        }
    }
    co_return out;
}

drogon::Task<StatusResult> FlutterwaveAdapter::checkStatus(
    const std::string& external_ref) {
    StatusResult out;
    out.external_ref = external_ref;
    const std::string path =
        std::string(kVerifyByRef) + "?tx_ref=" + http::urlEncode(external_ref);
    auto resp = co_await call("GET", path, nullptr);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "transaction verify");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    if (json.isMember("data") && json["data"].isObject()) {
        out.status = mapStatus(http::jsonString(json["data"], "status"));
        if (out.status == CanonicalStatus::Success &&
            json["data"].isMember("amount") && json["data"]["amount"].isNumeric()) {
            out.settled_amount_minor =
                http::majorToMinor(json["data"]["amount"].asDouble());
        }
    }
    co_return out;
}

bool FlutterwaveAdapter::verifyWebhook(const WebhookPayload& p) const {
    if (secret_key_.empty()) return false;  // fail closed
    if (p.signature_header.empty()) return false;
    // Preferred: hex HMAC-SHA256(raw_body, secret). Legacy: verif-hash == secret.
    const std::string expected =
        crypto::hmacSha256(secret_key_, p.raw_body);
    const std::string expected_hex = [expected] {
        static constexpr char kHex[] = "0123456789abcdef";
        std::string hex;
        for (unsigned char c : expected) {
            hex.push_back(kHex[c >> 4]);
            hex.push_back(kHex[c & 0x0f]);
        }
        return hex;
    }();
    return crypto::constantTimeEquals(expected_hex, p.signature_header) ||
           crypto::constantTimeEquals(secret_key_, p.signature_header);
}

WebhookPayload FlutterwaveAdapter::parseWebhook(const std::string& raw_body,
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
    const std::string event = http::jsonString(root, "event");
    std::string status;
    if (root.isMember("data") && root["data"].isObject()) {
        status = http::jsonString(root["data"], "status");
        p.external_ref = http::jsonString(root["data"], "tx_ref");
        if (p.external_ref.empty() && root["data"].isMember("id") &&
            root["data"]["id"].isNumeric()) {
            p.external_ref = std::to_string(root["data"]["id"].asInt64());
        }
    }
    if (event == "charge.completed") {
        p.canonical_event = "payment.succeeded";
        p.status_hint = CanonicalStatus::Success;
    } else if (event == "charge.failed") {
        p.canonical_event = "payment.failed";
        p.status_hint = CanonicalStatus::Failed;
    } else if (event == "transfer.completed") {
        p.canonical_event = "payout.succeeded";
        p.status_hint = CanonicalStatus::Success;
    } else if (event == "transfer.failed") {
        p.canonical_event = "payout.failed";
        p.status_hint = CanonicalStatus::Failed;
    } else {
        p.canonical_event = event;
        p.status_hint = mapStatus(status);
    }
    // "charge.completed" fires for both outcomes; an explicit provider
    // status in the body is authoritative over the event name.
    const auto mapped = mapStatus(status);
    if (mapped != CanonicalStatus::Unknown) {
        p.status_hint = mapped;
    }
    return p;
}

}  // namespace magmapay::gateway
