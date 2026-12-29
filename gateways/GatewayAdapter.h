#pragma once

#include "GatewayTypes.h"
#include <drogon/utils/coroutine.h>
#include <string>

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Normalized adapter contract (FR-1.2, Phase 2: coroutine operations).
// Every gateway -- MTN MoMo, Paystack, Flutterwave, Hubtel, mock, and future
// rails (Vodafone, AirtelTigo, GhIPSS GVIP, card PSP) -- implements this same
// interface so core routing/reconciliation never changes when a rail is added.
//
// Operations are coroutines (Drogon HttpClient calls inside); adapters throw
// GatewayError for provider failures (see GatewayTypes.h).
// ---------------------------------------------------------------------------
class GatewayAdapter {
public:
    virtual ~GatewayAdapter() = default;

    // Called once with declarative config from the registry (FR-1.3).
    virtual void configure(const GatewayConfig& cfg) = 0;
    virtual const GatewayConfig& config() const = 0;

    // --- Normalized operations ---
    virtual drogon::Task<InflowResult> initiateInflow(const InflowRequest& req) = 0;
    virtual drogon::Task<PayoutResult> initiatePayout(const PayoutRequest& req) = 0;
    virtual drogon::Task<StatusResult> checkStatus(const std::string& external_ref) = 0;

    // Cheap liveness probe for GatewayHealthPlugin (FR-1.7). Default:
    // credentials resolved. MTN overrides with a token fetch.
    virtual drogon::Task<bool> probeHealth();

    // Webhook handling: verify signature, then normalize to our event model.
    // Both are pure/synchronous. verifyWebhook fails closed (false) when the
    // adapter has no secret configured to verify against.
    virtual bool verifyWebhook(const WebhookPayload& payload) const = 0;
    virtual WebhookPayload parseWebhook(const std::string& raw_body,
                                        const std::string& signature_header) = 0;

    // Reconciliation: ingest a provider statement and return matched rows.
    // virtual ReconciliationResult reconcile(const std::string& statement) = 0; // TODO (Phase 6)

protected:
    GatewayConfig cfg_;

    // Resolve a credential reference to its secret. Phase 2 implementation:
    // reads an environment variable derived from the reference —
    // "MAGMAPAY_SECRET_" + ref uppercased, non-alphanumerics as '_'
    // (e.g. ref "gateway.mtn.collection.api_key" ->
    // MAGMAPAY_SECRET_GATEWAY_MTN_COLLECTION_API_KEY). Sandbox/dev only;
    // Vault/KMS replaces this behind the same function in Phase 8.
    // Returns "" when unset. Never log the returned value.
    std::string resolveSecret(const std::string& key) const;

    // Throws GatewayError("gateway_not_configured", retryable) when a required
    // secret resolved empty, so the router can fall back to another rail.
    void requireSecret(const std::string& value, const std::string& what) const;
};

}  // namespace magmapay::gateway
