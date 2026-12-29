#pragma once

#include "GatewayAdapter.h"
#include "../ProviderHttp.h"
#include <chrono>
#include <mutex>

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// MTN Mobile Money -- Collection API (request-to-pay). Phase 2 implementation
// against MTN's documented MoMo API; sandbox validation pending (FR-1.11).
//
//   POST /collection/token/                            -> OAuth2 token
//        Basic base64(apiUserId:apiKey) + Ocp-Apim-Subscription-Key header
//   POST /collection/v1_0/requesttopay                 -> collect
//        Bearer token, X-Reference-Id (UUIDv4, ours), X-Target-Environment,
//        Ocp-Apim-Subscription-Key; body payer MSISDN. 202 Accepted.
//   GET  /collection/v1_0/requesttopay/{referenceId}   -> status
//        SUCCESSFUL | FAILED | PENDING
// Credentials resolved as `<credential_ref>.subscription_key` / `.api_user_id`
// / `.api_key`; target environment (e.g. "mtn-ghana") from
// GatewayConfig.account_id, defaulting to "mtn-ghana".
//
// Payouts are NOT implemented here: MTN disbursements are a separate API
// product/callback set; initiatePayout throws unsupported_operation and the
// registry seeds MTN with collect-only capabilities.
//
// Callbacks: MTN does not sign them in the documented API. When a callback
// secret is configured (`<credential_ref>.callback_secret`) the ingress
// header must equal it; otherwise verifyWebhook fails closed and Phase 3
// ingress must IP-allowlist + recheck status via this adapter before
// crediting. Correlation: initiation stores our X-Reference-Id (returned as
// external_ref) alongside externalId=idempotency_key; callbacks carry
// externalId, so Phase 3 joins on the stored mapping.
// ---------------------------------------------------------------------------
class MtnMoMoAdapter : public GatewayAdapter {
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

    static CanonicalStatus mapStatus(const std::string& provider_status);
    static std::string newReferenceId();  // UUIDv4

    static constexpr const char* kBaseUrl = "https://proxy.momoapi.mtn.com";
    static constexpr const char* kTokenPath = "/collection/token/";
    static constexpr const char* kRequestToPay = "/collection/v1_0/requesttopay";

private:
    std::string subscription_key_;
    std::string api_user_id_;
    std::string api_key_;
    std::string callback_secret_;
    std::string target_environment_ = "mtn-ghana";

    mutable std::mutex token_mtx_;
    std::string access_token_;
    std::chrono::steady_clock::time_point token_expires_at_{};

    drogon::Task<std::string> accessToken();
    drogon::Task<http::ProviderResponse> authedCall(
        const std::string& method, const std::string& path,
        const Json::Value* body, const std::string& reference_id);
};

}  // namespace magmapay::gateway
