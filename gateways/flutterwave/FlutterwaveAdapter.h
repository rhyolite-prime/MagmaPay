#pragma once

#include "GatewayAdapter.h"
#include "../ProviderHttp.h"

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Flutterwave -- PSP aggregator (NG/GH/pan-Africa). Phase 2 implementation
// against the documented v3 API; sandbox validation pending (FR-1.11).
//
//   POST /payments                        -> collect (hosted link)
//   POST /transfers                       -> payout (bank or mobilemoney)
//   GET  /transactions/verify_by_reference?tx_ref= -> verify inflow
// Auth: Bearer <secret_key>.
// Webhook: header "Flutterwave-Signature" = hex HMAC-SHA256(raw_body, secret),
//   or legacy "verif-hash" equal to the secret. This adapter accepts either
//   (constant-time compared); ingress passes whichever header arrived.
//   Events: "charge.completed"/"charge.failed", "transfer.completed"/"transfer.failed".
// NOTE: Flutterwave amounts are MAJOR units (e.g. 10.50 GHS), unlike
// Paystack's minor units — conversion happens here.
// ---------------------------------------------------------------------------
class FlutterwaveAdapter : public GatewayAdapter {
public:
    void configure(const GatewayConfig& cfg) override;
    const GatewayConfig& config() const override { return cfg_; }

    drogon::Task<InflowResult> initiateInflow(const InflowRequest& req) override;
    drogon::Task<PayoutResult> initiatePayout(const PayoutRequest& req) override;
    drogon::Task<StatusResult> checkStatus(const std::string& external_ref) override;

    bool verifyWebhook(const WebhookPayload& payload) const override;
    WebhookPayload parseWebhook(const std::string& raw_body,
                                const std::string& signature_header) override;

    static CanonicalStatus mapStatus(const std::string& provider_status);

    static constexpr const char* kBaseUrl = "https://api.flutterwave.com/v3";
    static constexpr const char* kPayments = "/payments";
    static constexpr const char* kTransfers = "/transfers";
    static constexpr const char* kVerifyByRef = "/transactions/verify_by_reference";
    static constexpr const char* kVerifHashHeader = "verif-hash";

private:
    std::string secret_key_;

    drogon::Task<http::ProviderResponse> call(
        const std::string& method, const std::string& path,
        const Json::Value* body);
};

}  // namespace magmapay::gateway
