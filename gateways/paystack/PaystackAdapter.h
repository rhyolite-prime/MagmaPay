#pragma once

#include "GatewayAdapter.h"

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Paystack -- PSP aggregator (NG/GH). STUB representing implementation details.
//
// Real endpoints (base: https://api.paystack.co):
//   POST /transaction/initialize   -> collect; returns authorization_url
//   GET  /transaction/verify/{ref} -> verify inflow
//   POST /transfer/recipient       -> create transfer recipient
//   POST /transfer                 -> payout
//   GET  /transfer/{code}          -> payout status
// Auth: Bearer <secret_key> on all calls.
// Webhook: header "x-paystack-signature" = HMAC-SHA512(raw_body, secret_key).
//   Events: "charge.success" (inflow), "transfer.success"/"transfer.failed".
// NOTE: Paystack expects `amount` in the currency's minor unit (pesewas for GHS),
//       so MagmaPay's integer `amount_minor` maps directly — no *100 scaling.
// ---------------------------------------------------------------------------
class PaystackAdapter : public GatewayAdapter {
public:
    void configure(const GatewayConfig& cfg) override;
    const GatewayConfig& config() const override { return cfg_; }

    InflowResult initiateInflow(const InflowRequest& req) override;
    PayoutResult initiatePayout(const PayoutRequest& req) override;
    StatusResult checkStatus(const std::string& external_ref) override;

    bool verifyWebhook(const WebhookPayload& payload) const override;
    WebhookPayload parseWebhook(const std::string& raw_body,
                                const std::string& signature_header) override;

    static constexpr const char* kBaseUrl = "https://api.paystack.co";
    static constexpr const char* kInitialize = "/transaction/initialize";
    static constexpr const char* kVerifyPrefix = "/transaction/verify/";
    static constexpr const char* kRecipient = "/transfer/recipient";
    static constexpr const char* kTransfer = "/transfer";
    static constexpr const char* kSigHeader = "x-paystack-signature";

private:
    std::string secret_key_;  // resolved from credential_ref at configure()
    std::string hmacSha512(const std::string& body, const std::string& key) const;
};

}  // namespace magmapay::gateway
