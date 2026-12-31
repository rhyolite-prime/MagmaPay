#pragma once

#include "GatewayAdapter.h"

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// AirtelTigo -- Phase 9 rail onboarding stub (FR-1.4).
//
// Seeded disabled in migration 009. The adapter conforms to the normalized
// contract so enabling the rail later is a config + sandbox-validation task,
// not a core change. Until the sandbox proof in docs/OPERATIONS.md is
// complete, every operation fails closed with a retryable
// gateway_not_configured error (the router falls back to a validated rail),
// health probes report down, and webhook verification always fails.
// ---------------------------------------------------------------------------
class AirtelTigoAdapter : public GatewayAdapter {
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
    [[noreturn]] void notValidated(const char* operation) const;
};

}  // namespace magmapay::gateway
