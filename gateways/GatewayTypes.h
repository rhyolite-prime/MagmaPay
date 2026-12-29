#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Canonical (rail-agnostic) model
// Every adapter maps its provider-specific responses into these types so the
// rest of MagmaPay is rail-agnostic (FR-1.9).
// ---------------------------------------------------------------------------

enum class CanonicalStatus {
    Pending,   // initiated, awaiting confirmation
    Success,   // funds moved / confirmed
    Failed,    // terminal failure
    Reversed,  // rolled back via ledger reversal
    Expired,   // timed out before completion
    Unknown    // could not be classified
};

enum class Direction { In, Out, Both };

enum class GatewayCapability {
    Collect,         // can receive money (inflow)
    PayoutToWallet,  // can pay out to a mobile-money wallet
    PayoutToBank,    // can pay out to a bank account
    Refund,          // can refund a previous inflow
    Webhook          // delivers asynchronous status via webhook
};

// Declarative configuration loaded from the `gateway` registry table (FR-1.1).
// Credentials are referenced, never embedded (FR-1.3).
struct GatewayConfig {
    std::string id;
    std::string type;             // "paystack" | "flutterwave" | "hubtel" | ...
    std::string name;
    std::string base_url;         // provider API base
    std::string credential_ref;   // key into the secret store (never inline)
    std::string currency = "GHS";
    Direction directions = Direction::Both;
    std::vector<GatewayCapability> capabilities;
    int timeout_ms = 30000;
    bool enabled = true;
    // fee schedule + per-direction limits live in DB; omitted in stub.
};

struct InflowRequest {
    std::string merchant_id;
    std::string idempotency_key;
    int64_t amount_minor = 0;     // pesewas (GHS * 100)
    std::string currency = "GHS";
    std::string customer_ref;     // phone or email of payer
    std::string callback_url;     // webhook endpoint MagmaPay exposes
    std::string redirect_url;     // customer return URL
    std::string description;
};

struct InflowResult {
    std::string external_ref;     // provider transaction reference
    std::string instruction;      // checkout URL / USSD string / bank details
    CanonicalStatus status = CanonicalStatus::Pending;
};

struct PayoutRequest {
    std::string merchant_id;
    std::string idempotency_key;
    int64_t amount_minor = 0;
    std::string currency = "GHS";
    std::string destination_type;   // "bank" | "wallet" | "internal"
    std::string destination_ref;    // account number or wallet MSISDN
    std::string beneficiary_name;
};

struct PayoutResult {
    std::string external_ref;
    CanonicalStatus status = CanonicalStatus::Pending;
};

struct StatusResult {
    std::string external_ref;
    CanonicalStatus status = CanonicalStatus::Unknown;
    int64_t settled_amount_minor = 0;
};

// A normalized webhook event produced by parseWebhook() after signature verify.
struct WebhookPayload {
    std::string raw_body;
    std::string signature_header;
    std::string canonical_event;  // e.g. "payment.succeeded"
    CanonicalStatus status_hint = CanonicalStatus::Unknown;
    std::string external_ref;
};

}  // namespace magmapay::gateway
