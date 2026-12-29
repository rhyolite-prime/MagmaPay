#include "PaystackAdapter.h"
#include "../../core/auth/Crypto.h"
#include <json/json.h>

namespace magmapay::gateway {

void PaystackAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
    if (cfg_.base_url.empty()) cfg_.base_url = kBaseUrl;
    secret_key_ = resolveSecret(cfg_.credential_ref);
}

drogon::Task<http::ProviderResponse> PaystackAdapter::call(
    const std::string& method, const std::string& path, const Json::Value* body) {
    requireSecret(secret_key_, "Paystack secret key " +
                                   std::string("(credential_ref=") +
                                   cfg_.credential_ref + ")");
    const std::vector<std::pair<std::string, std::string>> headers{
        {"Authorization", "Bearer " + secret_key_},
        {"Accept", "application/json"}};
    co_return co_await http::callJson(cfg_, method, path, body, headers);
}

CanonicalStatus PaystackAdapter::mapStatus(const std::string& s) {
    if (s == "success") return CanonicalStatus::Success;
    if (s == "failed") return CanonicalStatus::Failed;
    if (s == "reversed") return CanonicalStatus::Reversed;
    if (s == "abandoned") return CanonicalStatus::Expired;
    if (s == "pending" || s == "processing") return CanonicalStatus::Pending;
    return CanonicalStatus::Unknown;
}

drogon::Task<InflowResult> PaystackAdapter::initiateInflow(
    const InflowRequest& req) {
    if (req.customer_ref.find('@') == std::string::npos) {
        throw GatewayError(
            "invalid_request",
            "paystack: customer_ref must be the payer email for checkout inflow",
            false);
    }
    Json::Value body;
    body["email"] = req.customer_ref;
    body["amount"] = req.amount_minor;  // pesewas direct (see header note)
    body["currency"] = req.currency;
    body["reference"] = req.idempotency_key;
    if (!req.callback_url.empty()) body["callback_url"] = req.callback_url;
    Json::Value metadata;
    metadata["merchant_id"] = req.merchant_id;
    metadata["idempotency_key"] = req.idempotency_key;
    if (!req.description.empty()) metadata["description"] = req.description;
    body["metadata"] = metadata;

    auto resp = co_await call("POST", kInitialize, &body);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "transaction initialize");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    if (json.isMember("status") && json["status"].isBool() && !json["status"].asBool()) {
        throw GatewayError("provider_rejected",
                           "paystack: initialize rejected: " +
                               http::jsonString(json, "message"),
                           false, resp.status, http::jsonString(json, "code"));
    }
    InflowResult out;
    if (json.isMember("data") && json["data"].isObject()) {
        out.instruction = http::jsonString(json["data"], "authorization_url");
        out.external_ref = http::jsonString(json["data"], "reference");
    }
    if (out.external_ref.empty()) out.external_ref = req.idempotency_key;
    out.status = CanonicalStatus::Pending;
    co_return out;
}

drogon::Task<PayoutResult> PaystackAdapter::initiatePayout(
    const PayoutRequest& req) {
    // 1) Create recipient.
    Json::Value recipient;
    if (req.destination_type == "wallet") {
        recipient["type"] = "mobile_money";
        recipient["account_number"] = req.destination_ref;
        recipient["bank_code"] = req.network.empty() ? req.bank_code : req.network;
        if (recipient["bank_code"].asString().empty()) {
            throw GatewayError(
                "invalid_request",
                "paystack: wallet payout requires network (MTN/VOD/ATL) as bank_code",
                false);
        }
    } else {
        recipient["type"] = "bank";
        recipient["account_number"] = req.destination_ref;
        recipient["bank_code"] = req.bank_code;
        if (req.bank_code.empty()) {
            throw GatewayError("invalid_request",
                               "paystack: bank payout requires bank_code", false);
        }
    }
    recipient["name"] = req.beneficiary_name;
    recipient["currency"] = req.currency;

    auto rresp = co_await call("POST", kRecipient, &recipient);
    if (rresp.status < 200 || rresp.status >= 300) {
        http::throwForStatus(cfg_.id, rresp, "transfer recipient create");
    }
    const auto rjson = http::requireObject(rresp, cfg_.id);
    std::string recipient_code;
    if (rjson.isMember("data") && rjson["data"].isObject()) {
        recipient_code = http::jsonString(rjson["data"], "recipient_code");
    }
    if (recipient_code.empty()) {
        throw GatewayError("malformed_response",
                           "paystack: recipient create returned no recipient_code",
                           false, rresp.status);
    }

    // 2) Initiate transfer.
    Json::Value transfer;
    transfer["source"] = "balance";
    transfer["amount"] = req.amount_minor;  // pesewas direct
    transfer["recipient"] = recipient_code;
    transfer["reference"] = req.idempotency_key;
    if (!req.description.empty()) transfer["reason"] = req.description;

    auto resp = co_await call("POST", kTransfer, &transfer);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "transfer initiate");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    PayoutResult out;
    out.status = CanonicalStatus::Pending;
    out.external_ref = req.idempotency_key;
    if (json.isMember("data") && json["data"].isObject()) {
        const std::string code = http::jsonString(json["data"], "transfer_code");
        if (!code.empty()) out.external_ref = code;
    }
    co_return out;
}

drogon::Task<StatusResult> PaystackAdapter::checkStatus(
    const std::string& external_ref) {
    StatusResult out;
    out.external_ref = external_ref;
    const bool is_transfer = external_ref.rfind("TRF_", 0) == 0;
    const std::string path =
        is_transfer ? std::string(kTransfer) + "/" + http::urlEncode(external_ref)
                    : std::string(kVerifyPrefix) + http::urlEncode(external_ref);
    auto resp = co_await call("GET", path, nullptr);
    if (resp.status < 200 || resp.status >= 300) {
        http::throwForStatus(cfg_.id, resp, "status check");
    }
    const auto json = http::requireObject(resp, cfg_.id);
    if (json.isMember("data") && json["data"].isObject()) {
        out.status = mapStatus(http::jsonString(json["data"], "status"));
        if (out.status == CanonicalStatus::Success &&
            json["data"].isMember("amount") && json["data"]["amount"].isNumeric()) {
            out.settled_amount_minor = json["data"]["amount"].asInt64();
        }
    }
    co_return out;
}

bool PaystackAdapter::verifyWebhook(const WebhookPayload& p) const {
    if (secret_key_.empty()) return false;  // fail closed: cannot verify
    const std::string expected = crypto::hmacSha512Hex(secret_key_, p.raw_body);
    return crypto::constantTimeEquals(expected, p.signature_header);
}

WebhookPayload PaystackAdapter::parseWebhook(const std::string& raw_body,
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
        return p;  // Unknown; caller logs raw body for forensics.
    }
    const std::string event = http::jsonString(root, "event");
    std::string ref;
    std::string status;
    if (root.isMember("data") && root["data"].isObject()) {
        ref = http::jsonString(root["data"], "reference");
        if (ref.empty()) ref = http::jsonString(root["data"], "transfer_code");
        status = http::jsonString(root["data"], "status");
    }
    p.external_ref = ref;
    if (event == "charge.success") {
        p.canonical_event = "payment.succeeded";
        p.status_hint = CanonicalStatus::Success;
    } else if (event == "charge.failed") {
        p.canonical_event = "payment.failed";
        p.status_hint = CanonicalStatus::Failed;
    } else if (event == "transfer.success") {
        p.canonical_event = "payout.succeeded";
        p.status_hint = CanonicalStatus::Success;
    } else if (event == "transfer.failed") {
        p.canonical_event = "payout.failed";
        p.status_hint = CanonicalStatus::Failed;
    } else if (event == "transfer.reversed") {
        p.canonical_event = "payout.reversed";
        p.status_hint = CanonicalStatus::Reversed;
    } else {
        p.canonical_event = event;
        p.status_hint = mapStatus(status);
    }
    // charge.success sometimes arrives with data.status still "success";
    // trust the event type over the status field when both present.
    if (p.status_hint == CanonicalStatus::Unknown) {
        p.status_hint = mapStatus(status);
    }
    return p;
}

}  // namespace magmapay::gateway
