#include "WebhookService.h"
#include "../audit/AuditService.h"
#include "../auth/Crypto.h"
#include "../auth/TotpService.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include <drogon/HttpClient.h>
#include <drogon/HttpRequest.h>
#include <drogon/drogon.h>
#include <algorithm>
#include <coroutine>
#include <ctime>
#include <set>

namespace magmapay::webhooks {
namespace {

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("webhook_unavailable",
                                    "Webhook service unavailable");
    }
    return db;
}

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

std::string sealAad(const std::string& subscriptionId,
                    const std::string& merchantId) {
    return "webhook:" + subscriptionId + ":" + merchantId;
}

std::string merchantScopeOf(const auth::IdentityCtx& ctx,
                            const std::string& overrideId) {
    if (ctx.isMerchant()) {
        if (!overrideId.empty() && overrideId != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden",
                "Merchants can only manage their own webhooks");
        }
        return ctx.merchantId;
    }
    return overrideId;
}

void requireWebhookRole(const auth::IdentityCtx& ctx, bool mutate) {
    // API-key actors: scopes were already enforced by RbacFilter.
    if (ctx.isApiKey()) return;
    if (ctx.isPlatform()) {
        if (ctx.role == "super_admin" || ctx.role == "operator" ||
            ctx.role == "finance_admin")
            return;
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    if (ctx.isMerchant()) {
        if (ctx.role == "admin" || ctx.role == "finance") return;
        if (!mutate && (ctx.role == "developer" || ctx.role == "staff"))
            return;
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    throw ApiError::forbidden("forbidden",
                              "Insufficient role for this operation");
}

void validateUrl(const std::string& url) {
    const bool https = url.compare(0, 8, "https://") == 0;
    const bool http = url.compare(0, 7, "http://") == 0;
    if ((!https && !http) || url.size() < 10 || url.size() > 2048) {
        throw ApiError::badRequest(
            "invalid_webhook_url", "url must be an http(s) URL");
    }
}

std::vector<std::string> validateEvents(std::vector<std::string> events) {
    std::sort(events.begin(), events.end());
    events.erase(std::unique(events.begin(), events.end()), events.end());
    if (events.empty()) {
        throw ApiError::badRequest("invalid_events",
                                   "At least one event type is required");
    }
    for (const auto& e : events) {
        if (!validWebhookEvent(e)) {
            throw ApiError::badRequest("invalid_events",
                                       "Unknown event type: " + e);
        }
    }
    return events;
}

std::string joinCsv(const std::vector<std::string>& values) {
    std::string out;
    for (const auto& v : values) {
        if (!out.empty()) out += ",";
        out += v;
    }
    return out;
}

std::vector<std::string> splitCsv(const std::string& csv) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos < csv.size()) {
        const std::size_t comma = csv.find(',', pos);
        const std::string one = csv.substr(
            pos, comma == std::string::npos ? std::string::npos : comma - pos);
        if (!one.empty()) out.push_back(one);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

Json::Value subscriptionToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["url"] = fieldStr(row["url"]);
    j["description"] = fieldStr(row["description"]);
    Json::Value events(Json::arrayValue);
    for (const auto& e : splitCsv(fieldStr(row["events"]))) events.append(e);
    j["events"] = events;
    j["status"] = fieldStr(row["status"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    return j;
}

const char* kSubscriptionCols =
    "id::text AS id, merchant_id::text AS merchant_id, url, description,"
    " events, status, created_at::text AS created_at,"
    " updated_at::text AS updated_at";

std::string toHexLower(const std::string& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char c : bytes) {
        out += kHex[(c >> 4) & 0xF];
        out += kHex[c & 0xF];
    }
    return out;
}

struct UrlParts {
    bool useSsl = true;
    std::string authority;  // host[:port] as written (may be DNS name)
    std::string path = "/";
};

UrlParts splitUrl(const std::string& url) {
    UrlParts parts;
    std::string rest = url;
    const std::size_t schemeEnd = rest.find("://");
    if (schemeEnd != std::string::npos) {
        parts.useSsl = rest.compare(0, schemeEnd, "https") == 0;
        rest = rest.substr(schemeEnd + 3);
    }
    const std::size_t slash = rest.find('/');
    std::string authority;
    if (slash == std::string::npos) {
        authority = rest;
    } else {
        authority = rest.substr(0, slash);
        parts.path = rest.substr(slash);
    }
    // Strip any userinfo; keep host[:port] verbatim for Drogon's
    // URL-form client factory (resolves DNS, parses the port).
    const std::size_t at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);
    parts.authority = authority;
    if (parts.path.empty()) parts.path = "/";
    return parts;
}

// Callback-style HTTP send wrapped as an awaitable (same pattern as
// gateways/ProviderHttp.cc): the send state lives in the awaitable until
// the co_await expression completes.
struct SendAwaitable {
    drogon::HttpClientPtr client;
    drogon::HttpRequestPtr request;
    double timeoutSeconds = 10.0;
    drogon::ReqResult result = drogon::ReqResult::BadResponse;
    drogon::HttpResponsePtr response;

    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) {
        client->sendRequest(
            request,
            [this, h](drogon::ReqResult r,
                      const drogon::HttpResponsePtr& resp) {
                result = r;
                response = resp;
                h.resume();
            },
            timeoutSeconds);
    }
    void await_resume() const noexcept {}
};

}  // namespace

// --- pure helpers -----------------------------------------------------------

const std::vector<std::string>& validWebhookEvents() {
    static const std::vector<std::string> kEvents = {
        "payment.succeeded", "payment.failed", "payment.expired",
        "payout.succeeded",  "payout.failed",  "transfer.completed",
        "transfer.received", "rail_float_low",
    };
    return kEvents;
}

bool validWebhookEvent(const std::string& event) {
    if (event == "*" || event == "ping") return true;
    const auto& vocab = validWebhookEvents();
    return std::find(vocab.begin(), vocab.end(), event) != vocab.end();
}

int64_t backoffSecondsForAttempt(int attempts) {
    static constexpr int64_t kBackoff[] = {15, 30, 60, 300, 900, 3600, 7200};
    const int idx = attempts - 1;
    if (idx < 0) return kBackoff[0];
    if (idx >= static_cast<int>(sizeof(kBackoff) / sizeof(kBackoff[0]))) {
        return kBackoff[sizeof(kBackoff) / sizeof(kBackoff[0]) - 1];
    }
    return kBackoff[idx];
}

std::string signWebhookHeader(const std::string& secret, int64_t timestamp,
                              const std::string& body) {
    const std::string signedPayload = std::to_string(timestamp) + "." + body;
    const std::string mac = crypto::hmacSha256(secret, signedPayload);
    return "t=" + std::to_string(timestamp) + ",v1=" + toHexLower(mac);
}

bool verifyWebhookHeader(const std::string& secret, int64_t timestamp,
                         const std::string& body,
                         const std::string& header) {
    const std::string expected = signWebhookHeader(secret, timestamp, body);
    return crypto::constantTimeEquals(expected, header);
}

// --- subscriptions ------------------------------------------------------------

drogon::Task<Json::Value> createSubscription(const auth::IdentityCtx& ctx,
                                             SubscriptionInput input,
                                             const std::string& ipAddress) {
    requireWebhookRole(ctx, true);
    const std::string merchantId = merchantScopeOf(ctx, input.merchantId);
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required");
    }
    validateUrl(input.url);
    const std::vector<std::string> events = validateEvents(input.events);
    const std::string eventsCsv = joinCsv(events);
    const std::string status = input.status.empty() ? "active" : input.status;
    if (status != "active" && status != "disabled") {
        throw ApiError::badRequest("invalid_status",
                                   "status must be active or disabled");
    }
    const std::string secret = "whsec_" + crypto::randomHex(24);

    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string insertSql =
        std::string("INSERT INTO webhook_subscription (merchant_id, url,"
                    " description, events, signing_secret_sealed, status,"
                    " created_by_id) VALUES ($1::uuid, $2, $3, $4, '', $5,"
                    " $6::uuid) RETURNING ") +
        kSubscriptionCols;
    auto rows = co_await tx->execSqlCoro(
        insertSql, merchantId, input.url, input.description, eventsCsv,
        status, ctx.subjectId);
    const std::string subscriptionId = fieldStr(rows[0]["id"]);
    const std::string sealed = auth::totp::sealSecret(
        secret, sealAad(subscriptionId, merchantId));
    co_await tx->execSqlCoro(
        "UPDATE webhook_subscription SET signing_secret_sealed = $1"
        " WHERE id = $2::uuid",
        sealed, subscriptionId);

    audit::AuditRecord rec = audit::forIdentity(
        ctx, "webhook.subscription.create", "webhook_subscription",
        subscriptionId);
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    Json::Value after = subscriptionToJson(rows[0]);
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("webhook_unavailable",
                                    "Subscription could not be created");
    }
    Json::Value out = subscriptionToJson(rows[0]);
    out["signingSecret"] = secret;
    co_return out;
}

drogon::Task<Json::Value> listSubscriptions(
    const auth::IdentityCtx& ctx, const std::string& merchantIdOverride) {
    requireWebhookRole(ctx, false);
    const std::string merchantId = merchantScopeOf(ctx, merchantIdOverride);
    auto db = requireDb();
    const std::string sql =
        std::string("SELECT ") + kSubscriptionCols +
        " FROM webhook_subscription"
        " WHERE ($1 = '' OR merchant_id = $1::uuid)"
        " ORDER BY created_at DESC LIMIT 200";
    auto rows = co_await db->execSqlCoro(sql, merchantId);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(subscriptionToJson(row));
    co_return out;
}

drogon::Task<Json::Value> updateSubscription(const auth::IdentityCtx& ctx,
                                             const std::string& subscriptionId,
                                             SubscriptionPatch patch,
                                             const std::string& ipAddress) {
    requireWebhookRole(ctx, true);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kSubscriptionCols +
        " FROM webhook_subscription WHERE id = $1::uuid FOR UPDATE";
    auto rows = co_await tx->execSqlCoro(selectSql, subscriptionId);
    if (rows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("subscription_not_found",
                                 "Webhook subscription not found");
    }
    const Json::Value before = subscriptionToJson(rows[0]);
    const std::string ownerMerchant = fieldStr(rows[0]["merchant_id"]);
    if (ctx.isMerchant() && ctx.merchantId != ownerMerchant) {
        if (tx) tx->rollback();
        throw ApiError::forbidden("forbidden",
                                  "Merchants can only manage their own webhooks");
    }
    std::string url = fieldStr(rows[0]["url"]);
    std::string description = fieldStr(rows[0]["description"]);
    std::string eventsCsv = fieldStr(rows[0]["events"]);
    std::string status = fieldStr(rows[0]["status"]);
    if (!patch.url.empty()) {
        validateUrl(patch.url);
        url = patch.url;
    }
    if (!patch.description.empty()) description = patch.description;
    if (!patch.events.empty()) {
        eventsCsv = joinCsv(validateEvents(patch.events));
    }
    if (!patch.status.empty()) {
        if (patch.status != "active" && patch.status != "disabled") {
            if (tx) tx->rollback();
            throw ApiError::badRequest("invalid_status",
                                       "status must be active or disabled");
        }
        status = patch.status;
    }
    const std::string updateSql =
        std::string("UPDATE webhook_subscription SET url = $1,"
                    " description = $2, events = $3, status = $4,"
                    " updated_at = now() WHERE id = $5::uuid RETURNING ") +
        kSubscriptionCols;
    auto updated = co_await tx->execSqlCoro(updateSql, url, description,
                                            eventsCsv, status,
                                            subscriptionId);
    Json::Value out = subscriptionToJson(updated[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "webhook.subscription.update", "webhook_subscription",
        subscriptionId);
    rec.merchantId = ownerMerchant;
    rec.ipAddress = ipAddress;
    rec.beforeState = before;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("webhook_unavailable",
                                    "Subscription could not be updated");
    }
    co_return out;
}

drogon::Task<Json::Value> pingSubscription(const auth::IdentityCtx& ctx,
                                           const std::string& subscriptionId) {
    requireWebhookRole(ctx, true);
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, merchant_id::text AS merchant_id, status"
        " FROM webhook_subscription WHERE id = $1::uuid",
        subscriptionId);
    if (rows.empty()) {
        throw ApiError::notFound("subscription_not_found",
                                 "Webhook subscription not found");
    }
    const std::string ownerMerchant = fieldStr(rows[0]["merchant_id"]);
    if (ctx.isMerchant() && ctx.merchantId != ownerMerchant) {
        throw ApiError::forbidden("forbidden",
                                  "Merchants can only manage their own webhooks");
    }
    Json::Value payload;
    payload["ping"] = true;
    payload["subscriptionId"] = subscriptionId;
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    const std::string payloadText = Json::writeString(builder, payload);
    auto inserted = co_await db->execSqlCoro(
        "INSERT INTO webhook_delivery (subscription_id, merchant_id,"
        " event_type, event_dedupe, payload, status)"
        " VALUES ($1::uuid, $2::uuid, 'ping', '', $3::jsonb, 'pending')"
        " RETURNING id::text AS id",
        subscriptionId, ownerMerchant, payloadText);
    Json::Value out;
    out["deliveryId"] = fieldStr(inserted[0]["id"]);
    out["subscriptionId"] = subscriptionId;
    out["queued"] = true;
    co_return out;
}

// --- deliveries ----------------------------------------------------------------

drogon::Task<Json::Value> listDeliveries(const auth::IdentityCtx& ctx,
                                         const std::string& subscriptionId,
                                         const std::string& status, int limit,
                                         const std::string& cursorTs,
                                         const std::string& cursorId) {
    requireWebhookRole(ctx, false);
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    const std::string merchantId = merchantScopeOf(ctx, "");
    auto db = requireDb();
    const std::string cursorTsBind =
        cursorTs.empty() ? std::string("infinity") : cursorTs;
    const std::string cursorIdBind =
        cursorId.empty() ? std::string("ffffffff-ffff-ffff-ffff-ffffffffffff")
                         : cursorId;
    const std::string sql =
        "SELECT id::text AS id, subscription_id::text AS subscription_id,"
        " merchant_id::text AS merchant_id, event_type, status, attempts,"
        " last_attempt_at::text AS last_attempt_at,"
        " next_attempt_at::text AS next_attempt_at, last_response_status,"
        " last_error, delivered_at::text AS delivered_at,"
        " created_at::text AS created_at FROM webhook_delivery"
        " WHERE ($1 = '' OR subscription_id = $1::uuid)"
        " AND ($2 = '' OR merchant_id = $2::uuid)"
        " AND ($3 = '' OR status = $3)"
        " AND (created_at, id) < ($4::timestamptz, $5::uuid)"
        " ORDER BY created_at DESC, id DESC LIMIT $6";
    auto rows = co_await db->execSqlCoro(
        sql, subscriptionId, merchantId, status, cursorTsBind, cursorIdBind,
        static_cast<int64_t>(limit) + 1);
    const bool hasMore = static_cast<int>(rows.size()) > limit;
    const int take = hasMore ? limit : static_cast<int>(rows.size());
    Json::Value items(Json::arrayValue);
    for (int i = 0; i < take; ++i) {
        const auto& row = rows[i];
        Json::Value j;
        j["id"] = fieldStr(row["id"]);
        j["subscriptionId"] = fieldStr(row["subscription_id"]);
        j["merchantId"] = fieldStr(row["merchant_id"]);
        j["eventType"] = fieldStr(row["event_type"]);
        j["status"] = fieldStr(row["status"]);
        j["attempts"] = row["attempts"].as<int>();
        j["lastAttemptAt"] = row["last_attempt_at"].isNull()
                                ? Json::nullValue
                                : Json::Value(fieldStr(row["last_attempt_at"]));
        j["nextAttemptAt"] = fieldStr(row["next_attempt_at"]);
        j["lastResponseStatus"] = row["last_response_status"].isNull()
                                      ? Json::nullValue
                                      : Json::Value(row["last_response_status"].as<int>());
        j["lastError"] = fieldStr(row["last_error"]);
        j["deliveredAt"] = row["delivered_at"].isNull()
                               ? Json::nullValue
                               : Json::Value(fieldStr(row["delivered_at"]));
        j["createdAt"] = fieldStr(row["created_at"]);
        items.append(j);
    }
    Json::Value out;
    out["items"] = items;
    if (hasMore && take > 0) {
        Json::Value cursor;
        cursor["createdAt"] = fieldStr(rows[take - 1]["created_at"]);
        cursor["id"] = fieldStr(rows[take - 1]["id"]);
        out["nextCursor"] = cursor;
    } else {
        out["nextCursor"] = Json::nullValue;
    }
    co_return out;
}

drogon::Task<Json::Value> replayDelivery(const auth::IdentityCtx& ctx,
                                         const std::string& deliveryId,
                                         const std::string& ipAddress) {
    requireWebhookRole(ctx, true);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto rows = co_await tx->execSqlCoro(
        "SELECT id::text AS id, merchant_id::text AS merchant_id, status"
        " FROM webhook_delivery WHERE id = $1::uuid FOR UPDATE",
        deliveryId);
    if (rows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("delivery_not_found", "Delivery not found");
    }
    const std::string ownerMerchant = fieldStr(rows[0]["merchant_id"]);
    if (ctx.isMerchant() && ctx.merchantId != ownerMerchant) {
        if (tx) tx->rollback();
        throw ApiError::forbidden("forbidden",
                                  "Merchants can only manage their own webhooks");
    }
    auto updated = co_await tx->execSqlCoro(
        "UPDATE webhook_delivery SET status = 'pending', attempts = 0,"
        " next_attempt_at = now(), last_error = '', updated_at = now()"
        " WHERE id = $1::uuid RETURNING id::text AS id, status,"
        " attempts, next_attempt_at::text AS next_attempt_at",
        deliveryId);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "webhook.delivery.replay", "webhook_delivery", deliveryId);
    rec.merchantId = ownerMerchant;
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["id"] = deliveryId;
    after["status"] = "pending";
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("webhook_unavailable",
                                    "Delivery could not be replayed");
    }
    Json::Value out;
    out["id"] = deliveryId;
    out["status"] = "pending";
    out["attempts"] = updated[0]["attempts"].as<int>();
    co_return out;
}

// --- worker ---------------------------------------------------------------------

namespace {

struct ClaimedDelivery {
    std::string id;
    std::string subscriptionId;
    std::string merchantId;
    std::string url;
    std::string sealedSecret;
    std::string eventType;
    std::string payloadText;
    int attempts = 0;
};

drogon::Task<int64_t> fanOutOutbox(const drogon::orm::DbClientPtr& db) {
    auto tx = co_await db->newTransactionCoro();
    auto events = co_await tx->execSqlCoro(
        "SELECT id::text AS id, merchant_id::text AS merchant_id,"
        " event_type, dedupe_key, payload::text AS payload"
        " FROM outbox_event WHERE published_at IS NULL"
        " ORDER BY created_at LIMIT 200 FOR UPDATE SKIP LOCKED");
    int64_t created = 0;
    for (const auto& ev : events) {
        const std::string merchantId = fieldStr(ev["merchant_id"]);
        const std::string eventType = fieldStr(ev["event_type"]);
        if (!merchantId.empty()) {
            auto subs = co_await tx->execSqlCoro(
                "SELECT id::text AS id FROM webhook_subscription"
                " WHERE merchant_id = $1::uuid AND status = 'active'"
                " AND (strpos(',' || events || ',', ',' || $2 || ',') > 0"
                "      OR events = '*')",
                merchantId, eventType);
            for (const auto& sub : subs) {
                auto inserted = co_await tx->execSqlCoro(
                    "INSERT INTO webhook_delivery (subscription_id,"
                    " merchant_id, outbox_event_id, event_type, event_dedupe,"
                    " payload, status) VALUES ($1::uuid, $2::uuid, $3::uuid,"
                    " $4, $5, $6::jsonb, 'pending')"
                    " ON CONFLICT (subscription_id, outbox_event_id)"
                    " WHERE outbox_event_id IS NOT NULL DO NOTHING",
                    fieldStr(sub["id"]), merchantId, fieldStr(ev["id"]),
                    eventType, fieldStr(ev["dedupe_key"]),
                    fieldStr(ev["payload"]));
                created += inserted.affectedRows();
            }
        }
        co_await tx->execSqlCoro(
            "UPDATE outbox_event SET published_at = now() WHERE id = $1::uuid",
            fieldStr(ev["id"]));
    }
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) LOG_ERROR << "webhook fan-out commit failed";
    co_return created;
}

}  // namespace

drogon::Task<DrainSummary> runWebhookWorker() {
    DrainSummary summary;
    auto db = requireDb();
    summary.deliveriesCreated = co_await fanOutOutbox(db);

    // Claim due deliveries (plus any stuck in 'processing' from a crashed
    // worker >5 min ago) and flip them to 'processing' atomically.
    auto claimedRows = co_await db->execSqlCoro(
        "WITH due AS (SELECT id, subscription_id FROM webhook_delivery"
        " WHERE (status IN ('pending', 'failed') AND next_attempt_at <= now())"
        " OR (status = 'processing' AND updated_at < now() - interval '5 minutes')"
        " ORDER BY next_attempt_at LIMIT 50 FOR UPDATE SKIP LOCKED)"
        " UPDATE webhook_delivery d SET status = 'processing',"
        " updated_at = now()"
        " FROM due JOIN webhook_subscription s ON s.id = due.subscription_id"
        " WHERE d.id = due.id"
        " RETURNING d.id::text AS id,"
        " d.subscription_id::text AS subscription_id,"
        " d.merchant_id::text AS merchant_id, d.event_type, d.attempts,"
        " d.payload::text AS payload, s.url, s.signing_secret_sealed");
    std::vector<ClaimedDelivery> due;
    {
        const auto& rows = claimedRows;
        for (const auto& row : rows) {
            ClaimedDelivery cd;
            cd.id = fieldStr(row["id"]);
            cd.subscriptionId = fieldStr(row["subscription_id"]);
            cd.merchantId = fieldStr(row["merchant_id"]);
            cd.url = fieldStr(row["url"]);
            cd.sealedSecret = fieldStr(row["signing_secret_sealed"]);
            cd.eventType = fieldStr(row["event_type"]);
            cd.payloadText = fieldStr(row["payload"]);
            cd.attempts = row["attempts"].as<int>();
            due.push_back(std::move(cd));
        }
    }

    for (const auto& cd : due) {
        const int nextAttempt = cd.attempts + 1;
        std::string secret;
        bool secretOk = true;
        std::string secretError;
        try {
            const std::string aad =
                sealAad(cd.subscriptionId, cd.merchantId);
            secret = auth::totp::openSecret(cd.sealedSecret, aad);
        } catch (const std::exception& e) {
            secretOk = false;
            secretError = e.what();
        }
        if (!secretOk) {
            LOG_ERROR << "webhook " << cd.id << " secret decrypt failed: "
                      << secretError;
            co_await db->execSqlCoro(
                "UPDATE webhook_delivery SET status = 'dead',"
                " attempts = $1, last_error = 'signing secret unavailable',"
                " updated_at = now() WHERE id = $2::uuid",
                static_cast<int32_t>(nextAttempt), cd.id);
            ++summary.deliveriesFailed;
            continue;
        }

        Json::Value envelope;
        envelope["id"] = cd.id;
        envelope["type"] = cd.eventType;
        envelope["created_at"] =
            std::to_string(static_cast<long long>(std::time(nullptr)));
        Json::Value data(Json::objectValue);
        {
            Json::Value parsed;
            Json::CharReaderBuilder builder;
            const std::unique_ptr<Json::CharReader> reader(
                builder.newCharReader());
            if (reader->parse(cd.payloadText.data(),
                              cd.payloadText.data() + cd.payloadText.size(),
                              &parsed, nullptr)) {
                data = parsed;
            }
        }
        envelope["data"] = data;
        Json::StreamWriterBuilder writer;
        writer["indentation"] = "";
        const std::string body = Json::writeString(writer, envelope);
        const int64_t timestamp =
            static_cast<int64_t>(std::time(nullptr));
        const std::string signature =
            signWebhookHeader(secret, timestamp, body);

        const UrlParts parts = splitUrl(cd.url);
        auto client = drogon::HttpClient::newHttpClient(
            std::string(parts.useSsl ? "https://" : "http://") +
            parts.authority);
        auto request = drogon::HttpRequest::newHttpRequest();
        request->setMethod(drogon::Post);
        request->setPath(parts.path);
        request->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        request->setBody(body);
        request->addHeader("MagmaPay-Signature", signature);
        request->addHeader("MagmaPay-Event-Id", cd.id);
        request->addHeader("MagmaPay-Event-Type", cd.eventType);

        SendAwaitable send{std::move(client), request, 10.0};
        co_await send;
        const bool transportOk =
            send.result == drogon::ReqResult::Ok && send.response;
        const int statusCode =
            transportOk ? static_cast<int>(send.response->getStatusCode()) : 0;
        const bool delivered = transportOk && statusCode >= 200 &&
                               statusCode < 300;

        if (delivered) {
            co_await db->execSqlCoro(
                "UPDATE webhook_delivery SET status = 'delivered',"
                " attempts = $1, last_attempt_at = now(),"
                " last_response_status = $2, last_error = '',"
                " delivered_at = now(), updated_at = now()"
                " WHERE id = $3::uuid",
                static_cast<int32_t>(nextAttempt),
                static_cast<int32_t>(statusCode), cd.id);
            ++summary.deliveriesDelivered;
            continue;
        }

        std::string errorText = transportOk
                                    ? "endpoint returned HTTP " +
                                          std::to_string(statusCode)
                                    : "transport failure contacting endpoint";
        const bool dead = nextAttempt >= kMaxDeliveryAttempts;
        const int64_t backoff = backoffSecondsForAttempt(nextAttempt);
        const std::string newStatus = dead ? "dead" : "failed";
        co_await db->execSqlCoro(
            "UPDATE webhook_delivery SET status = $1, attempts = $2,"
            " last_attempt_at = now(),"
            " next_attempt_at = now() + ($3 || ' seconds')::interval,"
            " last_response_status = $4, last_error = $5, updated_at = now()"
            " WHERE id = $6::uuid",
            newStatus, static_cast<int32_t>(nextAttempt),
            std::to_string(backoff), static_cast<int32_t>(statusCode),
            errorText, cd.id);
        ++summary.deliveriesFailed;
        if (dead) {
            LOG_ERROR << "webhook delivery " << cd.id
                      << " dead-lettered after " << nextAttempt
                      << " attempts: " << errorText;
            try {
                audit::AuditRecord rec = audit::forIdentity(
                    auth::IdentityCtx{}, "webhook.delivery.dead",
                    "webhook_delivery", cd.id);
                rec.merchantId = cd.merchantId;
                Json::Value after;
                after["eventType"] = cd.eventType;
                after["attempts"] = nextAttempt;
                after["lastError"] = errorText;
                after["subscriptionId"] = cd.subscriptionId;
                rec.afterState = after;
                co_await audit::record(db, rec);
            } catch (const std::exception& e) {
                LOG_WARN << "dead-letter audit failed: " << e.what();
            }
        }
    }
    co_return summary;
}

}  // namespace magmapay::webhooks
