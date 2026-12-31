#pragma once

#include "GatewayAdapter.h"
#include "../ProviderHttp.h"

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Hubtel -- Ghanaian PSP (mobile money + payments). Phase 2 implementation
// against the documented merchant-account API; sandbox validation pending
// (FR-1.11).
//
//   POST /merchantaccount/merchants/{acc}/receive/mobilemoney -> collect
//   POST /merchantaccount/merchants/{acc}/send/mobilemoney    -> payout
//   GET  /merchantaccount/merchants/{acc}/transactions/{id}   -> status
// Auth: HTTP Basic base64(client_id:client_secret), both resolved from the
// secret store as `<credential_ref>.client_id` / `.client_secret`.
// Merchant account number: GatewayConfig.account_id (or
// `<credential_ref>.merchant_account` secret when account_id is empty).
// Webhook: Hubtel callbacks are not HMAC-signed in the documented API; when
// a callback secret is configured (`<credential_ref>.callback_secret`) the
// header must be its hex HMAC-SHA256. Without one, verifyWebhook fails
// closed and Phase 3 ingress must rely on IP allowlisting + status recheck.
// Amounts are MAJOR units on this API.
// ---------------------------------------------------------------------------
class HubtelAdapter : public GatewayAdapter {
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
    static std::string basicAuthFor(const std::string& client_id,
                                     const std::string& client_secret);
    // Ghana MSISDN prefix -> Hubtel channel ("mtn" | "vodafone" |
    // "airteltigo"); "" when the prefix is not recognised. Heuristic tables
    // drift as ranges are reallocated — request.network overrides it.
    static std::string channelForMsisdn(const std::string& msisdn);

    static constexpr const char* kBaseUrl = "https://api.hubtel.com";
    static constexpr const char* kRecvMmo =
        "/merchantaccount/merchants/{acc}/receive/mobilemoney";
    static constexpr const char* kSendMmo =
        "/merchantaccount/merchants/{acc}/send/mobilemoney";
    static constexpr const char* kTxnStatus =
        "/merchantaccount/merchants/{acc}/transactions/";

private:
    std::string client_id_;
    std::string client_secret_;
    std::string callback_secret_;
    std::string merchant_account_;  // substituted into {acc} path segments

    std::string pathWithAccount(const char* pattern) const;
    drogon::Task<http::ProviderResponse> call(
        const std::string& method, const std::string& path,
        const Json::Value* body);
};

}  // namespace magmapay::gateway
