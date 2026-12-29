#pragma once

#include "GatewayAdapter.h"
#include "../ProviderHttp.h"

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Paystack -- PSP aggregator (NG/GH). Phase 2 implementation against the
// documented API (base: https://api.paystack.co); sandbox validation with
// real test keys still pending (FR-1.11) — endpoint shapes are not to be
// trusted in production without that evidence.
//
//   POST /transaction/initialize   -> collect; returns authorization_url
//   GET  /transaction/verify/{ref} -> verify inflow
//   POST /transfer/recipient       -> create transfer recipient
//   POST /transfer                 -> payout
//   GET  /transfer/{code}          -> payout status
// Auth: Bearer <secret_key> on all calls. Secret resolved from
// credential_ref (env MAGMAPAY_SECRET_<REF> in Phase 2).
// Webhook: header "x-paystack-signature" = hex HMAC-SHA512(raw_body, secret).
//   Events: "charge.success" (inflow), "transfer.success"/"transfer.failed".
// NOTE: Paystack expects `amount` in the currency's minor unit (pesewas for
// GHS), so MagmaPay's integer `amount_minor` maps directly — no *100 scaling.
// ---------------------------------------------------------------------------
class PaystackAdapter : public GatewayAdapter {
public:
    void configure(const GatewayConfig& cfg) override;
    const GatewayConfig& config() const override { return cfg_; }

    drogon::Task<InflowResult> initiateInflow(const InflowRequest& req) override;
    drogon::Task<PayoutResult> initiatePayout(const PayoutRequest& req) override;
    drogon::Task<StatusResult> checkStatus(const std::string& external_ref) override;

    bool verifyWebhook(const WebhookPayload& payload) const override;
    WebhookPayload parseWebhook(const std::string& raw_body,
                                const std::string& signature_header) override;

    // Provider status string -> canonical (public for contract tests).
    static CanonicalStatus mapStatus(const std::string& provider_status);

    static constexpr const char* kBaseUrl = "https://api.paystack.co";
    static constexpr const char* kInitialize = "/transaction/initialize";
    static constexpr const char* kVerifyPrefix = "/transaction/verify/";
    static constexpr const char* kRecipient = "/transfer/recipient";
    static constexpr const char* kTransfer = "/transfer";
    static constexpr const char* kSigHeader = "x-paystack-signature";

private:
    std::string secret_key_;  // resolved from credential_ref at configure()

    drogon::Task<http::ProviderResponse> call(
        const std::string& method, const std::string& path,
        const Json::Value* body);
};

}  // namespace magmapay::gateway
