#pragma once

#include "GatewayTypes.h"
#include <memory>
#include <string>

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Normalized adapter contract (FR-1.2).
// Every gateway -- Paystack, Flutterwave, Hubtel, MTN MoMo, GIP, card PSP --
// implements this same interface so the core routing/reconciliation code never
// changes when a rail is added (FR-1.1 / FR-1.2).
// ---------------------------------------------------------------------------
class GatewayAdapter {
public:
    virtual ~GatewayAdapter() = default;

    // Called once with declarative config from the registry (FR-1.3).
    virtual void configure(const GatewayConfig& cfg) = 0;
    virtual const GatewayConfig& config() const = 0;

    // --- Normalized operations ---
    virtual InflowResult initiateInflow(const InflowRequest& req) = 0;
    virtual PayoutResult initiatePayout(const PayoutRequest& req) = 0;
    virtual StatusResult checkStatus(const std::string& external_ref) = 0;

    // Webhook handling: verify signature, then normalize to our event model.
    virtual bool verifyWebhook(const WebhookPayload& payload) const = 0;
    virtual WebhookPayload parseWebhook(const std::string& raw_body,
                                        const std::string& signature_header) = 0;

    // Reconciliation: ingest a provider statement and return matched rows.
    // virtual ReconciliationResult reconcile(const std::string& statement) = 0; // TODO (Phase 6)

protected:
    GatewayConfig cfg_;

    // Resolve a credential_ref into its secret via the secret store (Vault/KMS).
    // Stub: returns empty; wire to real backend in Phase 2.
    std::string resolveSecret(const std::string& key) const;
};

}  // namespace magmapay::gateway
