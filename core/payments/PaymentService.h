#pragma once

#include "../auth/Identity.h"
#include "../../gateways/GatewayTypes.h"
#include <drogon/orm/DbClient.h>
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <cstdint>
#include <string>

namespace magmapay::payments {

// Settlement policy subset loaded from `settlement_policy` (FR-7.4).
struct SettlementPolicy {
    std::string id;  // settlement_policy row id (empty = built-in default)
    std::string schedule_type = "interval";  // interval|cron|daily_cutoff
    int interval_minutes = 120;
    std::string cron_expr;
    std::string cutoff_time;                 // "HH:MM" (daily_cutoff)
    std::string timezone = "Africa/Accra";
    int hold_minutes = 0;
    // Business-day calendar: "GH" skips Saturday/Sunday due instants (Phase 6,
    // FR-7.4); empty = no calendar skipping. Ghana public holidays are not
    // enumerated in v1 — weekends only.
    std::string business_day_calendar;
};

// Gateway fee: amount * fee_bps / 10000, rounded half-up, capped at amount
// (a fee can never exceed the payment). Pure.
int64_t computeFeeMinor(int64_t amount_minor, int fee_bps);

// Next settlement due instant (epoch seconds) for a policy evaluated at
// `now_epoch_s`, after applying hold_minutes. Pure.
//  - interval: next interval boundary (epoch-aligned), due == boundary if
//    `now` lands exactly on it.
//  - daily_cutoff: next cutoff HH:MM strictly after now (UTC clock; only
//    Africa/Accra==UTC and UTC are honoured — other zones fall back to the
//    same UTC instant until Phase 6 owns tz-correct scheduling).
//  - cron: 5-field cron (minute/hour/dom/month/dow with *, */n, a, a-b,
//    a-b/n, lists), searched up to 8 days ahead; invalid expressions fall
//    back to a 2-hour interval alignment.
//  - unknown type: now + hold (immediate).
int64_t nextSettlementDueEpoch(const SettlementPolicy& policy, int64_t now_epoch_s);

// Most-specific effective settlement policy for a merchant/rail pair
// (merchant-specific beats default; rail-specific beats all-rails; latest
// effective_from wins). Returns the built-in default (interval 120m, no
// hold, no calendar) when no row matches. Shared with the Phase 6
// settlement engine.
drogon::Task<SettlementPolicy> loadSettlementPolicy(
    const drogon::orm::DbClientPtr& db,
    const std::string& merchantId,
    const std::string& gatewayId);

struct CreatePaymentRequest {
    std::string merchant_id;       // platform realm: target merchant (required)
    std::string idempotency_key;
    int64_t amount_minor = 0;
    std::string currency = "GHS";
    std::string customer_ref;      // MSISDN or email, rail-dependent
    std::string network;           // optional MoMo network hint
    std::string rail_preference;   // optional gateway id preference
    std::string callback_url;
    std::string redirect_url;
    std::string description;
};

struct CreatePaymentResult {
    Json::Value payment;
    bool replayed = false;
};

struct WebhookApplyResult {
    std::string transaction_id;
    std::string status = "unknown";
    bool applied = false;     // this delivery changed state
    bool duplicate = false;   // terminal state already reached; safe no-op
    std::string reason;
};

// Creates an inflow payment: persists a pending transaction first
// (idempotency-safe), routes to a rail via GatewayRouter, records the rail
// instruction/reference, and — when the rail confirms synchronously — posts
// the success credit (pending balance + ledger + fee + outbox event).
drogon::Task<CreatePaymentResult> createPayment(const auth::IdentityCtx& ctx,
                                                CreatePaymentRequest req);

drogon::Task<Json::Value> getPayment(const auth::IdentityCtx& ctx,
                                     const std::string& payment_id);
drogon::Task<Json::Value> listPayments(const auth::IdentityCtx& ctx,
                                       const std::string& merchant_id_param,
                                       const std::string& status, int limit,
                                       const std::string& cursor_ts,
                                       const std::string& cursor_id);

// Applies a verified+parsed rail webhook to its transaction (FR-4.5):
// pending/expired + Success -> credit pending (or available when the
// settlement due instant is already reached), post ledger + fee, stamp
// settlement_due_at, emit payment.succeeded to the outbox. Pending +
// Failed -> failed + payment.failed event. Terminal states are safe
// no-ops (duplicate=true). Correlation is by (rail_id, external_ref) with
// an idempotency_key fallback (MTN callbacks carry externalId, not our
// X-Reference-Id).
drogon::Task<WebhookApplyResult> applyWebhookOutcome(
    const std::string& gateway_id, const gateway::WebhookPayload& parsed);

// FR-4.4 expiry sweep: pending inflows older than ttl become `expired`
// (+ payment.expired outbox events). A late success callback can still
// credit an expired payment (funds arrived); a late failure cannot move it.
// Returns the number expired.
drogon::Task<int64_t> expireStalePayments(int64_t ttl_seconds);

}  // namespace magmapay::payments
