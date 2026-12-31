#pragma once

#include <cstdint>
#include <exception>
#include <optional>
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

inline const char* canonicalStatusName(CanonicalStatus s) {
    switch (s) {
        case CanonicalStatus::Pending: return "pending";
        case CanonicalStatus::Success: return "success";
        case CanonicalStatus::Failed: return "failed";
        case CanonicalStatus::Reversed: return "reversed";
        case CanonicalStatus::Expired: return "expired";
        case CanonicalStatus::Unknown: return "unknown";
    }
    return "unknown";
}

inline std::optional<CanonicalStatus> parseCanonicalStatus(const std::string& name) {
    if (name == "pending" || name == "processing") return CanonicalStatus::Pending;
    if (name == "success" || name == "successful") return CanonicalStatus::Success;
    if (name == "failed" || name == "failure") return CanonicalStatus::Failed;
    if (name == "reversed") return CanonicalStatus::Reversed;
    if (name == "expired" || name == "abandoned") return CanonicalStatus::Expired;
    if (name == "unknown") return CanonicalStatus::Unknown;
    return std::nullopt;
}

enum class Direction { In, Out, Both };

inline const char* directionName(Direction d) {
    switch (d) {
        case Direction::In: return "in";
        case Direction::Out: return "out";
        case Direction::Both: return "both";
    }
    return "both";
}

inline std::optional<Direction> parseDirection(const std::string& name) {
    if (name == "in") return Direction::In;
    if (name == "out") return Direction::Out;
    if (name == "both") return Direction::Both;
    return std::nullopt;
}

enum class GatewayCapability {
    Collect,         // can receive money (inflow)
    PayoutToWallet,  // can pay out to a mobile-money wallet
    PayoutToBank,    // can pay out to a bank account
    Refund,          // can refund a previous inflow
    Webhook          // delivers asynchronous status via webhook
};

inline const char* capabilityName(GatewayCapability c) {
    switch (c) {
        case GatewayCapability::Collect: return "collect";
        case GatewayCapability::PayoutToWallet: return "payout_wallet";
        case GatewayCapability::PayoutToBank: return "payout_bank";
        case GatewayCapability::Refund: return "refund";
        case GatewayCapability::Webhook: return "webhook";
    }
    return "unknown";
}

inline std::optional<GatewayCapability> parseCapability(const std::string& name) {
    if (name == "collect") return GatewayCapability::Collect;
    if (name == "payout_wallet" || name == "payout-to-wallet")
        return GatewayCapability::PayoutToWallet;
    if (name == "payout_bank" || name == "payout-to-bank")
        return GatewayCapability::PayoutToBank;
    if (name == "refund") return GatewayCapability::Refund;
    if (name == "webhook") return GatewayCapability::Webhook;
    return std::nullopt;
}

inline bool hasCapability(const std::vector<GatewayCapability>& caps,
                          GatewayCapability wanted) {
    for (auto c : caps) {
        if (c == wanted) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Adapter failure (Phase 2). Adapters throw this instead of returning partial
// results; `retryable` drives router fallback (FR-1.5): transient provider
// failures (5xx, timeouts, missing credentials on one rail) fall through to
// the next-ranked adapter, terminal rejections (4xx validation/auth) do not.
// ---------------------------------------------------------------------------
class GatewayError : public std::exception {
public:
    GatewayError(std::string code, std::string message, bool retryable = false,
                 int http_status = 0, std::string provider_code = {})
        : code_(std::move(code)),
          message_(std::move(message)),
          retryable_(retryable),
          http_status_(http_status),
          provider_code_(std::move(provider_code)) {}

    const char* what() const noexcept override { return message_.c_str(); }
    const std::string& code() const noexcept { return code_; }
    const std::string& message() const noexcept { return message_; }
    bool retryable() const noexcept { return retryable_; }
    int http_status() const noexcept { return http_status_; }
    const std::string& provider_code() const noexcept { return provider_code_; }

private:
    std::string code_;
    std::string message_;
    bool retryable_;
    int http_status_;
    std::string provider_code_;
};

// Declarative configuration loaded from the `gateway` registry table (FR-1.1).
// Credentials are referenced, never embedded (FR-1.3); sub-credentials are
// resolved as `<credential_ref>.<name>` (e.g. `.api_key`) — see
// GatewayAdapter::resolveSecret.
struct GatewayConfig {
    std::string id;
    std::string type;             // "paystack" | "flutterwave" | "hubtel" | "mtn_momo" | "mock"
    std::string name;
    std::string base_url;         // provider API base (no trailing slash)
    std::string credential_ref;   // secret-store reference, never a secret
    std::string currency = "GHS";
    Direction directions = Direction::Both;
    std::vector<GatewayCapability> capabilities;
    int timeout_ms = 30000;
    bool enabled = true;
    int fee_bps = 0;                 // routing cost estimate, basis points (FR-1.5/1.8)
    int64_t min_amount_minor = 0;    // 0 = no minimum
    int64_t max_amount_minor = 0;    // 0 = no maximum
    std::string account_id;          // provider sub-account/environment (Hubtel merchant account, MTN target environment)
};

struct InflowRequest {
    std::string merchant_id;
    std::string idempotency_key;
    int64_t amount_minor = 0;     // pesewas (GHS * 100)
    std::string currency = "GHS";
    std::string customer_ref;     // phone (MSISDN) or email of payer, rail-dependent
    std::string network;          // optional MoMo network: "mtn" | "vodafone" | "airteltigo"
    std::string callback_url;     // webhook endpoint MagmaPay exposes
    std::string redirect_url;     // customer return URL
    std::string description;
};

struct InflowResult {
    std::string gateway_id;       // set by the router: rail that produced this
    std::string external_ref;     // provider transaction reference
    std::string instruction;      // checkout URL / USSD string / bank details
    CanonicalStatus status = CanonicalStatus::Pending;
};

struct PayoutRequest {
    std::string merchant_id;
    std::string idempotency_key;
    int64_t amount_minor = 0;
    std::string currency = "GHS";
    std::string destination_type;   // "bank" | "wallet"
    std::string destination_ref;    // account number or wallet MSISDN
    std::string beneficiary_name;
    std::string network;            // MoMo network for wallet payouts ("mtn"/"vodafone"/"airteltigo") or provider bank code
    std::string bank_code;          // bank payouts: provider bank code (e.g. Paystack)
    std::string callback_url;       // optional provider webhook target
    std::string description;
};

struct PayoutResult {
    std::string gateway_id;       // set by the router: rail that produced this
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
