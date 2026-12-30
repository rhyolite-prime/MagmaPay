#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>
#include <vector>

namespace magmapay::webhooks {

// FR-10 outbound webhooks (Phase 7): merchant subscriptions receive signed
// copies of domain events from the transactional outbox. Delivery is
// at-least-once with exponential-ish backoff and a dead-letter state;
// merchants can replay dead/failed deliveries. Signing secrets are sealed
// at rest (AES-256-GCM, AAD-bound to the subscription) and shown once.
//
// Signature scheme (documented for merchants in docs/DEVELOPER.md):
//   header:  MagmaPay-Signature: t=<unix seconds>,v1=<hex hmac-sha256>
//   signed:  "<t>.<raw request body>"
// with HMAC key = the subscription signing secret.

const std::vector<std::string>& validWebhookEvents();
bool validWebhookEvent(const std::string& event);

// Seconds to wait before the next attempt after `attempts` failures
// (attempts is the failure count AFTER incrementing, 1-based).
int64_t backoffSecondsForAttempt(int attempts);
constexpr int kMaxDeliveryAttempts = 8;

std::string signWebhookHeader(const std::string& secret, int64_t timestamp,
                              const std::string& body);
bool verifyWebhookHeader(const std::string& secret, int64_t timestamp,
                         const std::string& body, const std::string& header);

struct SubscriptionInput {
    std::string merchantId;  // resolved/scoped by the service
    std::string url;
    std::string description;
    std::vector<std::string> events;
    std::string status;  // active | disabled
};

struct SubscriptionPatch {
    std::string url;           // empty = unchanged
    std::string description;   // empty = unchanged
    std::vector<std::string> events;  // empty = unchanged
    std::string status;        // empty = unchanged
};

// Returns subscription JSON incl. one-time `signingSecret`.
drogon::Task<Json::Value> createSubscription(const auth::IdentityCtx& ctx,
                                             SubscriptionInput input,
                                             const std::string& ipAddress);
drogon::Task<Json::Value> listSubscriptions(const auth::IdentityCtx& ctx,
                                            const std::string& merchantIdOverride);
drogon::Task<Json::Value> updateSubscription(const auth::IdentityCtx& ctx,
                                             const std::string& subscriptionId,
                                             SubscriptionPatch patch,
                                             const std::string& ipAddress);
// Sends a signed {ping:true} delivery immediately (queued for the worker).
drogon::Task<Json::Value> pingSubscription(const auth::IdentityCtx& ctx,
                                           const std::string& subscriptionId);

drogon::Task<Json::Value> listDeliveries(const auth::IdentityCtx& ctx,
                                         const std::string& subscriptionId,
                                         const std::string& status, int limit,
                                         const std::string& cursorTs,
                                         const std::string& cursorId);
drogon::Task<Json::Value> replayDelivery(const auth::IdentityCtx& ctx,
                                         const std::string& deliveryId,
                                         const std::string& ipAddress);

struct DrainSummary {
    int64_t eventsScanned = 0;
    int64_t deliveriesCreated = 0;
    int64_t deliveriesDelivered = 0;
    int64_t deliveriesFailed = 0;  // includes dead-letter transitions
};

// Worker entry points (scheduler in main.cc; safe to call concurrently).
// fanOutOutbox turns unpublished outbox events into deliveries for active
// subscriptions and marks them published.
drogon::Task<DrainSummary> runWebhookWorker();

}  // namespace magmapay::webhooks
