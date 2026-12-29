#include "MockGatewayAdapter.h"
#include "../../core/auth/Crypto.h"
#include <json/json.h>

namespace magmapay::gateway {

void MockGatewayAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
}

std::string MockGatewayAdapter::refFor(const std::string& idempotency_key) const {
    return cfg_.id + ":" + idempotency_key;
}

drogon::Task<InflowResult> MockGatewayAdapter::initiateInflow(
    const InflowRequest& req) {
    if (req.idempotency_key.find("fail-init") != std::string::npos) {
        throw GatewayError("provider_unavailable",
                           "mock: simulated transient inflow failure", true);
    }
    InflowResult out;
    out.external_ref = refFor(req.idempotency_key);
    out.instruction = "mock://checkout/" + out.external_ref;
    out.status = CanonicalStatus::Pending;
    co_return out;
}

drogon::Task<PayoutResult> MockGatewayAdapter::initiatePayout(
    const PayoutRequest& req) {
    if (req.amount_minor == 13) {
        throw GatewayError("provider_unavailable",
                           "mock: simulated transient payout failure", true);
    }
    PayoutResult out;
    out.external_ref = refFor(req.idempotency_key);
    out.status = CanonicalStatus::Pending;
    co_return out;
}

drogon::Task<StatusResult> MockGatewayAdapter::checkStatus(
    const std::string& external_ref) {
    StatusResult out;
    out.external_ref = external_ref;
    out.status = external_ref.find("fail") != std::string::npos
                     ? CanonicalStatus::Failed
                     : CanonicalStatus::Success;
    co_return out;
}

drogon::Task<bool> MockGatewayAdapter::probeHealth() {
    co_return true;
}

bool MockGatewayAdapter::verifyWebhook(const WebhookPayload& p) const {
    return crypto::constantTimeEquals(std::string("mock_ok"),
                                      p.signature_header);
}

WebhookPayload MockGatewayAdapter::parseWebhook(const std::string& raw_body,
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
    p.external_ref = http::jsonString(root, "reference");
    p.canonical_event = http::jsonString(root, "event");
    if (p.canonical_event.empty()) p.canonical_event = "payment.unknown";
    const auto parsed = parseCanonicalStatus(http::jsonString(root, "status"));
    p.status_hint = parsed.value_or(CanonicalStatus::Unknown);
    return p;
}

}  // namespace magmapay::gateway
