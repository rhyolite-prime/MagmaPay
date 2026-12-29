#pragma once

#include "GatewayAdapter.h"
#include "../ProviderHttp.h"

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// MockGateway (Phase 2): deterministic in-process rail for contract tests,
// router tests and sandbox demos. No network, no secrets.
//
// Behaviour knobs (by convention, for tests):
//  - inflow with idempotency_key containing "fail-init" throws a retryable
//    provider_unavailable GatewayError (exercises router fallback);
//  - payout with amount_minor == 13 throws the same (fallback probe);
//  - checkStatus: refs containing "fail" -> Failed, everything else Success;
//  - verifyWebhook: signature_header must equal "mock_ok";
//  - parseWebhook: JSON {event, reference, status} passthrough mapping.
// external_ref is "<gateway_id>:<idempotency_key>" so tests can tell which
// adapter instance produced a result.
// ---------------------------------------------------------------------------
class MockGatewayAdapter : public GatewayAdapter {
public:
    void configure(const GatewayConfig& cfg) override;
    const GatewayConfig& config() const override { return cfg_; }

    drogon::Task<InflowResult> initiateInflow(const InflowRequest& req) override;
    drogon::Task<PayoutResult> initiatePayout(const PayoutRequest& req) override;
    drogon::Task<StatusResult> checkStatus(const std::string& external_ref) override;
    drogon::Task<bool> probeHealth() override;

    bool verifyWebhook(const WebhookPayload& payload) const override;
    WebhookPayload parseWebhook(const std::string& raw_body,
                                const std::string& signature_header) override;

private:
    std::string refFor(const std::string& idempotency_key) const;
};

}  // namespace magmapay::gateway
