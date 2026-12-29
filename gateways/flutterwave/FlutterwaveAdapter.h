#pragma once

#include "GatewayAdapter.h"

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Flutterwave -- PSP aggregator (NG/GH/pan-Africa). STUB.
//
// Real endpoints (base: https://api.flutterwave.com/v3):
//   POST /payments                  -> collect (hosted link / charge)
//   POST /charges?type=mobilemoneyghana -> GH mobile-money collect
//   POST /transfers                 -> payout (bank or mobilemoney)
//   GET  /transactions/{id}/verify  -> verify
// Auth: Bearer <secret_key>.
// Webhook: compare header "verif-hash" to secret, OR HMAC-SHA256(raw_body,secret).
//   Events: "charge.completed" (inflow), "transfer.completed"/"transfer.failed".
// ---------------------------------------------------------------------------
class FlutterwaveAdapter : public GatewayAdapter {
public:
    void configure(const GatewayConfig& cfg) override;
    const GatewayConfig& config() const override { return cfg_; }

    InflowResult initiateInflow(const InflowRequest& req) override;
    PayoutResult initiatePayout(const PayoutRequest& req) override;
    StatusResult checkStatus(const std::string& external_ref) override;

    bool verifyWebhook(const WebhookPayload& payload) const override;
    WebhookPayload parseWebhook(const std::string& raw_body,
                                const std::string& signature_header) override;

    static constexpr const char* kBaseUrl = "https://api.flutterwave.com/v3";
    static constexpr const char* kPayments = "/payments";
    static constexpr const char* kChargesMmo = "/charges?type=mobilemoneyghana";
    static constexpr const char* kTransfers = "/transfers";
    static constexpr const char* kVerifyPrefix = "/transactions/";
    static constexpr const char* kVerifySuffix = "/verify";
    static constexpr const char* kVerifHashHeader = "verif-hash";

private:
    std::string secret_key_;
    std::string hmacSha256(const std::string& body, const std::string& key) const;
};

}  // namespace magmapay::gateway
