#pragma once

#include "GatewayAdapter.h"

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Hubtel -- Ghanaian PSP (mobile money + payments). STUB.
//
// Real endpoints (base e.g. https://api.hubtel.com):
//   POST /merchantaccount/merchants/{acc}/receive/mobilemoney -> collect
//   POST /merchantaccount/merchants/{acc}/send/mobilemoney    -> payout
//   GET  /merchantaccount/merchants/{acc}/transactions/{id}   -> status
// Auth: HTTP Basic (ClientId:ClientSecret, base64) OR Bearer token.
// Webhook: Hubtel posts callback to the URL you register; verify by shared
//          secret / HMAC per Hubtel docs.
// ---------------------------------------------------------------------------
class HubtelAdapter : public GatewayAdapter {
public:
    void configure(const GatewayConfig& cfg) override;
    const GatewayConfig& config() const override { return cfg_; }

    InflowResult initiateInflow(const InflowRequest& req) override;
    PayoutResult initiatePayout(const PayoutRequest& req) override;
    StatusResult checkStatus(const std::string& external_ref) override;

    bool verifyWebhook(const WebhookPayload& payload) const override;
    WebhookPayload parseWebhook(const std::string& raw_body,
                                const std::string& signature_header) override;

    static constexpr const char* kRecvMmo =
        "/merchantaccount/merchants/{acc}/receive/mobilemoney";
    static constexpr const char* kSendMmo =
        "/merchantaccount/merchants/{acc}/send/mobilemoney";
    static constexpr const char* kTxnStatus =
        "/merchantaccount/merchants/{acc}/transactions/";

private:
    std::string client_id_;
    std::string client_secret_;
    std::string merchant_account_;  // substituted into {acc} path segments
    std::string basicAuthHeader() const;
};

}  // namespace magmapay::gateway
