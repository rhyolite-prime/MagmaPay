#include "VodafoneAdapter.h"

namespace magmapay::gateway {

void VodafoneAdapter::configure(const GatewayConfig& cfg) {
    cfg_ = cfg;
}

void VodafoneAdapter::notValidated(const char* operation) const {
    throw GatewayError(
        "gateway_not_configured",
        "Vodafone " + std::string(operation) +
            " unavailable: rail seeded (Phase 9) but sandbox validation is "
            "pending -- see docs/OPERATIONS.md rail onboarding checklist",
        true);
}

drogon::Task<InflowResult> VodafoneAdapter::initiateInflow(
    const InflowRequest& /*req*/) {
    notValidated("initiateInflow");
    co_return InflowResult{};
}

drogon::Task<PayoutResult> VodafoneAdapter::initiatePayout(
    const PayoutRequest& /*req*/) {
    notValidated("initiatePayout");
    co_return PayoutResult{};
}

drogon::Task<StatusResult> VodafoneAdapter::checkStatus(
    const std::string& /*external_ref*/) {
    notValidated("checkStatus");
    co_return StatusResult{};
}

drogon::Task<bool> VodafoneAdapter::probeHealth() {
    co_return false;
}

bool VodafoneAdapter::verifyWebhook(const WebhookPayload& /*payload*/) const {
    return false;
}

WebhookPayload VodafoneAdapter::parseWebhook(const std::string& raw_body,
                                            const std::string& sig) {
    WebhookPayload p;
    p.raw_body = raw_body;
    p.signature_header = sig;
    p.canonical_event = "payment.unknown";
    p.status_hint = CanonicalStatus::Unknown;
    return p;
}

}  // namespace magmapay::gateway
