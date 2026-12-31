#pragma once

#include "../auth/Identity.h"
#include "PaymentService.h"  // WebhookApplyResult, computeFeeMinor
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <cstdint>
#include <string>
#include <vector>

namespace magmapay::payments {

struct CreatePayoutRequest {
    std::string merchant_id;        // platform realm: target merchant
    std::string idempotency_key;
    int64_t amount_minor = 0;
    std::string currency = "GHS";
    std::string destination_type;   // bank|wallet|internal
    std::string destination_ref;    // account no / MSISDN / receiver merchant_code
    std::string beneficiary_name;
    std::string network;            // wallet: mtn|vodafone|airteltigo (derived when empty)
    std::string bank_code;          // bank: provider bank code
    std::string beneficiary_id;     // optional saved beneficiary (overrides inline fields)
    std::string rail_preference;    // optional gateway id preference
    std::string callback_url;
    std::string description;
    std::string payout_batch_id;    // internal: set by bulk creation
};

struct CreatePayoutResult {
    Json::Value payout;
    bool replayed = false;
};

// Creates a payout (FR-5.1): validates the destination (FR-5.2), checks
// merchant limits + rail float (FR-5.3), shows the fee (FR-5.4) and
// reserve-debits the wallet (amount+fee) in one transaction, leaving the
// payout `pending` for the async worker (FR-5.5). Destination `internal`
// executes an instant ledger transfer instead (FR-6) and returns a
// succeeded payout record.
drogon::Task<CreatePayoutResult> createPayout(const auth::IdentityCtx& ctx,
                                              CreatePayoutRequest req);

struct BulkPayoutRequest {
    std::string merchant_id;
    std::string batch_key;  // required; default per-item idempotency keys derive from it
    std::string currency = "GHS";
    std::vector<CreatePayoutRequest> items;
};

// Bulk payout (FR-5.7): creates a payout_batch and one pending payout per
// item (per-item failures are reported inline, never abort the batch).
drogon::Task<Json::Value> createBulkPayouts(const auth::IdentityCtx& ctx,
                                            BulkPayoutRequest req);

drogon::Task<Json::Value> getPayout(const auth::IdentityCtx& ctx,
                                    const std::string& payout_id);
drogon::Task<Json::Value> listPayouts(const auth::IdentityCtx& ctx,
                                      const std::string& merchant_id_param,
                                      const std::string& status,
                                      const std::string& payout_batch_id,
                                      int limit, const std::string& cursor_ts,
                                      const std::string& cursor_id);

// Async worker tick (FR-5.5/5.6): claims pending payouts, dispatches them
// via the router, records rail references, and polls `processing` payouts
// for confirmation. Failures reverse the reserve debit with compensating
// ledger entries. Safe to call concurrently (atomic claim per row).
// Returns rows progressed this tick.
drogon::Task<int64_t> processPendingPayouts(int limit);

// Applies a verified payout webhook (payout.succeeded/failed): success
// finalizes; failure reverses the reserve (FR-5.6). Duplicate-safe.
drogon::Task<WebhookApplyResult> applyPayoutWebhook(
    const std::string& gateway_id, const gateway::WebhookPayload& parsed);

// Low-float sweep (FR-3.4): rail_float safeguarding accounts below their
// threshold emit a deduped `rail_float_low` outbox alert (once per day per
// account) and a warning log. Returns newly-alerted accounts.
drogon::Task<int64_t> checkRailFloatAlerts();

}  // namespace magmapay::payments
