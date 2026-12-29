#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::settlement {

// Settlement policies + batch engine (Phase 6, FR-7.4/7.7/7.8).
//
// Policies are effective-dated rows: updates close the current row
// (effective_to) and insert a successor, never mutating history. The batch
// engine selects succeeded inflows sitting in the pending bucket whose
// settlement_due_at has arrived, groups them by resolved policy, verifies
// safeguarding cover per currency, then moves pending -> available with
// double-entry ledger postings. Held items keep settlement_state='pending'
// and roll to the next eligible batch with a recorded reason.

struct PolicyInput {
    std::string merchantId;   // empty = platform default for all merchants
    std::string gatewayId;    // empty = all rails
    std::string scheduleType; // interval|cron|daily_cutoff
    int intervalMinutes = 0;
    std::string cronExpr;
    std::string cutoffTime;   // HH:MM
    std::string timezone;  // empty = Africa/Accra (default applied on create)
    int holdMinutes = 0;
    std::string businessDayCalendar;  // "" | "GH"
    std::string effectiveFrom;        // ISO timestamp, empty = now (create/update)
    bool enabled = true;
};

struct EvaluateResult {
    int merchantsScanned = 0;
    int batchesReleased = 0;
    int batchesHeld = 0;
    int itemsReleased = 0;
    int itemsHeld = 0;
};

drogon::Task<Json::Value> listPolicies(const auth::IdentityCtx& ctx,
                                       const std::string& merchantIdFilter);

// The caller's effective policy (merchant callers) or the platform default.
drogon::Task<Json::Value> effectivePolicy(const auth::IdentityCtx& ctx,
                                          const std::string& merchantIdOverride,
                                          const std::string& gatewayId);

drogon::Task<Json::Value> createPolicy(const auth::IdentityCtx& ctx,
                                       PolicyInput input,
                                       const std::string& ipAddress);

// Effective-dated update: closes the current row and inserts a successor.
drogon::Task<Json::Value> updatePolicy(const auth::IdentityCtx& ctx,
                                       const std::string& policyId,
                                       PolicyInput patch,
                                       const std::string& ipAddress);

// Runs one engine pass over all due pending items. Safe to call on every
// tick / manually: batch idempotency keys make windows exactly-once.
drogon::Task<EvaluateResult> evaluateSettlements(const auth::IdentityCtx& actor,
                                                 const std::string& ipAddress);

drogon::Task<Json::Value> listBatches(const auth::IdentityCtx& ctx,
                                      const std::string& merchantIdOverride,
                                      const std::string& status,
                                      int limit,
                                      const std::string& cursorTs,
                                      const std::string& cursorId);

drogon::Task<Json::Value> getBatch(const auth::IdentityCtx& ctx,
                                   const std::string& batchId);

}  // namespace magmapay::settlement
