#include "SettlementService.h"
#include "../audit/AuditService.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include "../payments/PaymentService.h"
#include <drogon/drogon.h>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <map>
#include <set>

namespace magmapay::settlement {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

bool isUuidLike(const std::string& s) {
    if (s.size() != 36) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else if (!std::isxdigit(static_cast<unsigned char>(s[i]))) {
            return false;
        }
    }
    return true;
}

std::string optJsonStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

Json::Value policyToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = row["merchant_id"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["merchant_id"]));
    j["gatewayId"] = row["gateway_id"].isNull()
                         ? Json::nullValue
                         : Json::Value(fieldStr(row["gateway_id"]));
    j["scheduleType"] = fieldStr(row["schedule_type"]);
    j["intervalMinutes"] = row["interval_minutes"].isNull()
                               ? Json::nullValue
                               : Json::Value(row["interval_minutes"].as<int>());
    j["cronExpr"] = row["cron_expr"].isNull()
                        ? Json::nullValue
                        : Json::Value(fieldStr(row["cron_expr"]));
    j["cutoffTime"] = row["cutoff_time"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["cutoff_time"]));
    j["timezone"] = fieldStr(row["timezone"]);
    j["holdMinutes"] = row["hold_minutes"].as<int>();
    j["businessDayCalendar"] = fieldStr(row["business_day_calendar"]);
    j["effectiveFrom"] = fieldStr(row["effective_from"]);
    j["effectiveTo"] = row["effective_to"].isNull()
                           ? Json::nullValue
                           : Json::Value(fieldStr(row["effective_to"]));
    j["enabled"] = row["enabled"].as<bool>();
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    return j;
}

constexpr const char* kPolicyCols =
    "id::text AS id, merchant_id::text AS merchant_id, gateway_id,"
    " schedule_type, interval_minutes, cron_expr,"
    " cutoff_time::text AS cutoff_time, timezone, hold_minutes,"
    " business_day_calendar, effective_from::text AS effective_from,"
    " effective_to::text AS effective_to, enabled,"
    " created_at::text AS created_at, updated_at::text AS updated_at";

void validatePolicyInput(const PolicyInput& in, bool requireSchedule) {
    if (requireSchedule) {
        if (in.scheduleType != "interval" && in.scheduleType != "cron" &&
            in.scheduleType != "daily_cutoff") {
            throw ApiError::badRequest(
                "invalid_schedule_type",
                "scheduleType must be interval, cron or daily_cutoff");
        }
        if (in.scheduleType == "interval" && in.intervalMinutes <= 0) {
            throw ApiError::badRequest(
                "invalid_interval", "intervalMinutes must be positive");
        }
        if (in.scheduleType == "cron" && in.cronExpr.empty()) {
            throw ApiError::badRequest("invalid_cron", "cronExpr is required");
        }
        if (in.scheduleType == "daily_cutoff" && in.cutoffTime.empty()) {
            throw ApiError::badRequest("invalid_cutoff",
                                       "cutoffTime (HH:MM) is required");
        }
    }
    if (!in.businessDayCalendar.empty() && in.businessDayCalendar != "GH") {
        throw ApiError::badRequest(
            "invalid_calendar",
            "businessDayCalendar must be empty or GH (v1)");
    }
    if (in.holdMinutes < 0) {
        throw ApiError::badRequest("invalid_hold", "holdMinutes must be >= 0");
    }
    if (in.timezone.empty() || in.timezone.size() > 64) {
        throw ApiError::badRequest("invalid_timezone", "Invalid timezone");
    }
    if (!in.merchantId.empty() && !isUuidLike(in.merchantId)) {
        throw ApiError::badRequest("invalid_merchant_id",
                                   "merchantId must be a UUID");
    }
}

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("settlement_unavailable",
                                    "Settlement service unavailable");
    }
    return db;
}

// Tenant scope for reads: merchants see only their own rows.
std::string readScope(const auth::IdentityCtx& ctx,
                      const std::string& overrideId) {
    if (ctx.isMerchant()) {
        if (!overrideId.empty() && overrideId != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden", "Merchants can only access their own data");
        }
        return ctx.merchantId;
    }
    return overrideId;
}

struct DueItem {
    std::string id;
    std::string walletId;
    std::string railId;
    std::string currency;
    std::string externalRef;
    int64_t amount = 0;
    int64_t fee = 0;
    int64_t net() const { return amount - fee; }
};

struct GroupOutcome {
    int released = 0;
    int held = 0;
    bool batchCreated = false;
    bool batchHeld = false;
};

// Materializes the built-in default policy row for a merchant when no
// policy row matched (keeps batch.policy_id NOT NULL and windows stable).
drogon::Task<std::string> materializeDefaultPolicy(
    const drogon::orm::DbClientPtr& db, const std::string& merchantId) {
    auto rows = co_await db->execSqlCoro(
        "INSERT INTO settlement_policy (merchant_id, gateway_id,"
        " schedule_type, interval_minutes, timezone, hold_minutes,"
        " business_day_calendar)"
        " VALUES ($1::uuid, NULL, 'interval', 120, 'Africa/Accra', 0, '')"
        " RETURNING id::text",
        merchantId);
    co_return fieldStr(rows[0]["id"]);
}

// Releases (or holds) one merchant+policy group of due items in a single
// transaction. See SettlementService.h for the rules.
drogon::Task<GroupOutcome> processGroup(const drogon::orm::DbClientPtr& db,
                                        const std::string& merchantId,
                                        const std::string& policyId,
                                        const std::string& gatewayIdForBatch,
                                        const std::vector<DueItem>& items,
                                        const std::string& windowEndEpoch,
                                        const audit::AuditRecord& actorBase) {
    GroupOutcome outcome;
    // Idempotency key identifies this exact item set within the current
    // minute bucket: a retried tick (same items, same minute) is a no-op,
    // while a different due set in the same second still forms its own
    // batch. FNV-1a over the (deterministically ordered) item ids.
    uint64_t itemHash = 1469598103934665603ULL;
    for (const auto& item : items) {
        for (char c : item.id) {
            itemHash ^= static_cast<unsigned char>(c);
            itemHash *= 1099511628211ULL;
        }
        itemHash ^= 0xffULL;
        itemHash *= 1099511628211ULL;
    }
    char hashBuf[17];
    std::snprintf(hashBuf, sizeof(hashBuf), "%016llx",
                  static_cast<unsigned long long>(itemHash));
    const std::string keyPrefix = "settle:" + merchantId + ":" + policyId +
                                  ":" + hashBuf + ":";
    auto tx = co_await db->newTransactionCoro();

    // Attempt suffix: the first evaluation of this item set uses attempt 0.
    // If it was HELD (e.g. safeguarding break), a later tick re-evaluates
    // the same set under the next attempt so a fixed pool can release
    // without waiting out a time bucket. A released batch for the set is
    // terminal (items have left 'pending', so this is belt-and-braces).
    auto prior = co_await tx->execSqlCoro(
        "SELECT count(*)::bigint AS n FROM settlement_batch"
        " WHERE merchant_id = $1::uuid"
        " AND idempotency_key LIKE $2 || '%'",
        merchantId, keyPrefix);
    const int64_t attempt = prior.empty() ? 0 : prior[0]["n"].as<int64_t>();
    const std::string idemKey = keyPrefix + std::to_string(attempt);
    auto existing = co_await tx->execSqlCoro(
        "SELECT status FROM settlement_batch"
        " WHERE merchant_id = $1::uuid AND idempotency_key = $2",
        merchantId, idemKey);
    if (!existing.empty() &&
        fieldStr(existing[0]["status"]) == "released") {
        if (tx) tx->rollback();
        co_return outcome;
    }

    // Window start: end of the previous batch for this merchant+policy.
    auto prev = co_await tx->execSqlCoro(
        "SELECT COALESCE(max(window_end), to_timestamp(0))::text AS w"
        " FROM settlement_batch WHERE merchant_id = $1::uuid AND policy_id = $2::uuid",
        merchantId, policyId);
    const std::string windowStart = fieldStr(prev[0]["w"]);

    int64_t gross = 0;
    int64_t fees = 0;
    std::set<std::string> currencies;
    for (const auto& item : items) {
        gross += item.amount;
        fees += item.fee;
        currencies.insert(item.currency);
    }

    // Safeguarding verification (FR-7.7): the merchant's total customer
    // liability per currency (available + pending across wallets) must be
    // covered by the active safeguarding pool for that currency. No pool
    // configured -> no gate (dev/sandbox), recorded in the batch reason path.
    std::string holdReason;
    for (const auto& ccy : currencies) {
        auto pool = co_await tx->execSqlCoro(
            "SELECT count(*)::bigint AS n,"
            " COALESCE(SUM(balance_minor),0)::bigint AS bal"
            " FROM safeguarding_account WHERE account_type = 'safeguarding'"
            " AND currency = $1 AND status = 'active'",
            ccy);
        const int64_t poolCount = pool.empty() ? 0 : pool[0]["n"].as<int64_t>();
        if (poolCount == 0) continue;
        const int64_t poolBal = pool[0]["bal"].as<int64_t>();
        auto liability = co_await tx->execSqlCoro(
            "SELECT COALESCE(SUM(available_minor + pending_minor),0)::bigint AS bal"
            " FROM wallet WHERE merchant_id = $1::uuid AND currency = $2",
            merchantId, ccy);
        const int64_t liabilityBal =
            liability.empty() ? 0 : liability[0]["bal"].as<int64_t>();
        if (liabilityBal > poolBal) {
            holdReason = "safeguarding_break:" + ccy +
                         ":liability=" + std::to_string(liabilityBal) +
                         " pool=" + std::to_string(poolBal);
            break;
        }
    }

    const std::string batchStatus =
        holdReason.empty() ? std::string("checking") : std::string("held");
    auto batchRows = co_await tx->execSqlCoro(
        "INSERT INTO settlement_batch (merchant_id, policy_id, window_start,"
        " window_end, gross_minor, fee_minor, net_minor, txn_count, status,"
        " idempotency_key, hold_reason)"
        " VALUES ($1::uuid, $2::uuid, $3::timestamptz,"
        " to_timestamp($4::bigint), $5, $6, $7, $8, $9, $10, $11)"
        " RETURNING id::text",
        merchantId, policyId, windowStart, windowEndEpoch, gross, fees,
        gross - fees, static_cast<int32_t>(items.size()),
        batchStatus,
        idemKey, holdReason);
    const std::string batchId = fieldStr(batchRows[0]["id"]);
    outcome.batchCreated = true;
    const std::string batchShort =
        "settlement:" + batchId.substr(0, 8);

    if (!holdReason.empty()) {
        for (const auto& item : items) {
            co_await tx->execSqlCoro(
                "INSERT INTO settlement_item (batch_id, transaction_id,"
                " merchant_id, gross_minor, fee_minor, net_minor, status, reason)"
                " VALUES ($1::uuid, $2::uuid, $3::uuid, $4, $5, $6, 'held', $7)",
                batchId, item.id, merchantId, item.amount, item.fee,
                item.net(), holdReason);
            ++outcome.held;
        }
        outcome.batchHeld = true;
        audit::AuditRecord rec = actorBase;
        rec.action = "settlement.batch.held";
        rec.entityType = "settlement_batch";
        rec.entityId = batchId;
        rec.merchantId = merchantId;
        Json::Value after;
        after["grossMinor"] = gross;
        after["feeMinor"] = fees;
        after["netMinor"] = gross - fees;
        after["txnCount"] = static_cast<int64_t>(items.size());
        after["holdReason"] = holdReason;
        rec.afterState = after;
        co_await audit::record(tx, rec);
        db::CommitTransaction committer{std::move(tx)};
        const bool ok = co_await committer;
        if (!ok) LOG_ERROR << "settlement held-batch commit failed";
        co_return outcome;
    }

    int64_t releasedGross = 0;
    int64_t releasedFees = 0;
    int releasedCount = 0;
    std::string firstHeldReason;
    // Items arrive ordered by (wallet_id, due, id) for stable locking.
    for (const auto& item : items) {
        const int64_t net = item.net();
        const std::string outKey = "settle-release:" + item.id + ":out";
        const std::string inKey = "settle-release:" + item.id + ":in";
        std::string itemReason;
        auto walletRows = co_await tx->execSqlCoro(
            "SELECT available_minor, pending_minor FROM wallet"
            " WHERE id = $1::uuid FOR UPDATE",
            item.walletId);
        if (walletRows.empty()) {
            itemReason = "wallet_missing";
        } else {
            const int64_t available = walletRows[0]["available_minor"].as<int64_t>();
            const int64_t pending = walletRows[0]["pending_minor"].as<int64_t>();
            if (pending < net) {
                itemReason = "insufficient_pending";
            } else if (net == 0) {
                // Fee consumed the whole collection: nothing sits in
                // pending to move (and ledger_entry forbids 0 amounts).
                // Falls through to the state update below via itemReason
                // staying empty and skipping postings.
                auto updated = co_await tx->execSqlCoro(
                    "UPDATE \"transaction\" SET settlement_state = 'released',"
                    " settled_at = now(), settlement_batch_id = $1::uuid,"
                    " updated_at = now()"
                    " WHERE id = $2::uuid AND settlement_state = 'pending'",
                    batchId, item.id);
                if (updated.affectedRows() != 1) {
                    itemReason = "state_changed";
                }
            } else {
                const int64_t totalAfter = available + pending;
                co_await tx->execSqlCoro(
                    "UPDATE wallet SET pending_minor = pending_minor - $1,"
                    " available_minor = available_minor + $2, version = version + 1,"
                    " updated_at = now() WHERE id = $3::uuid",
                    net, net, item.walletId);
                co_await tx->execSqlCoro(
                    "INSERT INTO ledger_entry (account_code, merchant_id,"
                    " wallet_id, transaction_id, direction, amount_minor,"
                    " currency, balance_after_minor, reference, idempotency_key)"
                    " VALUES ('customer_wallet', $1::uuid, $2::uuid, $3::uuid,"
                    " 'debit', $4, $5, $6, $7, $8)",
                    merchantId, item.walletId, item.id, net, item.currency,
                    totalAfter, batchShort, outKey);
                co_await tx->execSqlCoro(
                    "INSERT INTO ledger_entry (account_code, merchant_id,"
                    " wallet_id, transaction_id, direction, amount_minor,"
                    " currency, balance_after_minor, reference, idempotency_key)"
                    " VALUES ('customer_wallet', $1::uuid, $2::uuid, $3::uuid,"
                    " 'credit', $4, $5, $6, $7, $8)",
                    merchantId, item.walletId, item.id, net, item.currency,
                    totalAfter, batchShort, inKey);
                auto updated = co_await tx->execSqlCoro(
                    "UPDATE \"transaction\" SET settlement_state = 'released',"
                    " settled_at = now(), settlement_batch_id = $1::uuid,"
                    " updated_at = now()"
                    " WHERE id = $2::uuid AND settlement_state = 'pending'",
                    batchId, item.id);
                if (updated.affectedRows() != 1) {
                    itemReason = "state_changed";
                }
            }
        }
        if (itemReason.empty()) {
            co_await tx->execSqlCoro(
                "INSERT INTO settlement_item (batch_id, transaction_id,"
                " merchant_id, gross_minor, fee_minor, net_minor, status, reason)"
                " VALUES ($1::uuid, $2::uuid, $3::uuid, $4, $5, $6, 'released', '')",
                batchId, item.id, merchantId, item.amount, item.fee, net);
            releasedGross += item.amount;
            releasedFees += item.fee;
            ++releasedCount;
            ++outcome.released;
        } else {
            co_await tx->execSqlCoro(
                "INSERT INTO settlement_item (batch_id, transaction_id,"
                " merchant_id, gross_minor, fee_minor, net_minor, status, reason)"
                " VALUES ($1::uuid, $2::uuid, $3::uuid, $4, $5, $6, 'held', $7)",
                batchId, item.id, merchantId, item.amount, item.fee, net,
                itemReason);
            ++outcome.held;
            if (firstHeldReason.empty()) firstHeldReason = itemReason;
        }
    }

    const std::string finalStatus =
        releasedCount > 0 ? "released" : "held";
    const std::string finalReason =
        releasedCount > 0 ? std::string{} : firstHeldReason;
    co_await tx->execSqlCoro(
        "UPDATE settlement_batch SET status = $1, gross_minor = $2,"
        " fee_minor = $3, net_minor = $4, txn_count = $5, hold_reason = $6,"
        " approved_at = CASE WHEN $7 THEN now() ELSE approved_at END,"
        " released_at = CASE WHEN $7 THEN now() ELSE released_at END,"
        " updated_at = now() WHERE id = $8::uuid",
        finalStatus, releasedGross, releasedFees, releasedGross - releasedFees,
        static_cast<int32_t>(releasedCount), finalReason,
        releasedCount > 0, batchId);
    outcome.batchHeld = releasedCount == 0;

    audit::AuditRecord rec = actorBase;
    rec.action = releasedCount > 0 ? "settlement.batch.released"
                                   : "settlement.batch.held";
    rec.entityType = "settlement_batch";
    rec.entityId = batchId;
    rec.merchantId = merchantId;
    Json::Value after;
    after["grossMinor"] = releasedGross;
    after["feeMinor"] = releasedFees;
    after["netMinor"] = releasedGross - releasedFees;
    after["txnCount"] = releasedCount;
    after["heldCount"] = outcome.held;
    after["holdReason"] = finalReason;
    after["gatewayId"] = gatewayIdForBatch;
    rec.afterState = after;
    co_await audit::record(tx, rec);

    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) LOG_ERROR << "settlement batch commit failed";
    co_return outcome;
}

}  // namespace

drogon::Task<Json::Value> listPolicies(const auth::IdentityCtx& ctx,
                                       const std::string& merchantIdFilter) {
    const std::string scope = readScope(ctx, merchantIdFilter);
    auto db = requireDb();
    const std::string sql =
        std::string("SELECT ") + kPolicyCols +
        " FROM settlement_policy"
        " WHERE ($1 = '' OR merchant_id IS NULL OR merchant_id = $1::uuid)"
        " ORDER BY (merchant_id IS NOT NULL) DESC, gateway_id NULLS LAST,"
        " effective_from DESC LIMIT 200";
    auto rows = co_await db->execSqlCoro(sql, scope);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) {
        // Merchants see the platform defaults plus their own rows; platform
        // callers passing merchant_id=X see defaults plus X's rows.
        out.append(policyToJson(row));
    }
    co_return out;
}

drogon::Task<Json::Value> effectivePolicy(const auth::IdentityCtx& ctx,
                                          const std::string& merchantIdOverride,
                                          const std::string& gatewayId) {
    const std::string merchantId = readScope(ctx, merchantIdOverride);
    auto db = requireDb();
    const payments::SettlementPolicy policy =
        co_await payments::loadSettlementPolicy(db, merchantId, gatewayId);
    Json::Value j;
    j["isDefault"] = policy.id.empty();
    j["id"] = policy.id.empty() ? Json::nullValue : Json::Value(policy.id);
    j["merchantId"] = merchantId.empty() ? Json::nullValue : Json::Value(merchantId);
    j["gatewayId"] = gatewayId.empty() ? Json::nullValue : Json::Value(gatewayId);
    j["scheduleType"] = policy.schedule_type;
    j["intervalMinutes"] = policy.interval_minutes;
    j["cronExpr"] = policy.cron_expr.empty() ? Json::nullValue
                                             : Json::Value(policy.cron_expr);
    j["cutoffTime"] = policy.cutoff_time.empty()
                          ? Json::nullValue
                          : Json::Value(policy.cutoff_time);
    j["timezone"] = policy.timezone;
    j["holdMinutes"] = policy.hold_minutes;
    j["businessDayCalendar"] = policy.business_day_calendar;
    co_return j;
}

drogon::Task<Json::Value> createPolicy(const auth::IdentityCtx& ctx,
                                       PolicyInput input,
                                       const std::string& ipAddress) {
    if (input.timezone.empty()) input.timezone = "Africa/Accra";
    validatePolicyInput(input, true);
    auto db = requireDb();
    if (!input.merchantId.empty()) {
        auto m = co_await db->execSqlCoro(
            "SELECT id::text AS id FROM merchant WHERE id = $1::uuid",
            input.merchantId);
        if (m.empty()) {
            throw ApiError::badRequest("merchant_not_found", "Merchant not found");
        }
    }
    if (!input.gatewayId.empty()) {
        auto g = co_await db->execSqlCoro(
            "SELECT id FROM gateway WHERE id = $1", input.gatewayId);
        if (g.empty()) {
            throw ApiError::badRequest("gateway_not_found", "Gateway not found");
        }
    }
    const std::string effectiveFrom =
        input.effectiveFrom.empty() ? std::string("now()") : input.effectiveFrom;
    const bool hasEffectiveFrom = !input.effectiveFrom.empty();
    auto rows = co_await db->execSqlCoro(
        std::string("INSERT INTO settlement_policy (merchant_id, gateway_id,"
                    " schedule_type, interval_minutes, cron_expr, cutoff_time,"
                    " timezone, hold_minutes, business_day_calendar,"
                    " effective_from, enabled)"
                    " VALUES (CASE WHEN $1 = '' THEN NULL ELSE $1::uuid END,"
                    " CASE WHEN $2 = '' THEN NULL ELSE $2 END,"
                    " $3, CASE WHEN $4 = 0 THEN NULL ELSE $4 END,"
                    " CASE WHEN $5 = '' THEN NULL ELSE $5 END,"
                    " CASE WHEN $6 = '' THEN NULL ELSE $6::time END,"
                    " $7, $8, $9,"
                    " CASE WHEN $10 = 'now()' THEN now() ELSE $10::timestamptz END,"
                    " $11) RETURNING ") +
            kPolicyCols,
        input.merchantId, input.gatewayId, input.scheduleType,
        input.intervalMinutes, input.cronExpr, input.cutoffTime,
        input.timezone, input.holdMinutes, input.businessDayCalendar,
        effectiveFrom, input.enabled);
    (void)hasEffectiveFrom;
    Json::Value created = policyToJson(rows[0]);
    audit::AuditRecord rec =
        audit::forIdentity(ctx, "settlement.policy.create",
                           "settlement_policy", created["id"].asString());
    rec.merchantId = input.merchantId;
    rec.afterState = created;
    rec.ipAddress = ipAddress;
    co_await audit::record(db, rec);
    co_return created;
}

drogon::Task<Json::Value> updatePolicy(const auth::IdentityCtx& ctx,
                                       const std::string& policyId,
                                       PolicyInput patch,
                                       const std::string& ipAddress) {
    if (!isUuidLike(policyId)) {
        throw ApiError::badRequest("invalid_policy_id", "Invalid policy id");
    }
    validatePolicyInput(patch, false);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto current = co_await tx->execSqlCoro(
        std::string("SELECT ") + kPolicyCols +
            " FROM settlement_policy WHERE id = $1::uuid FOR UPDATE",
        policyId);
    if (current.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("policy_not_found", "Settlement policy not found");
    }
    if (!current[0]["effective_to"].isNull()) {
        if (tx) tx->rollback();
        throw ApiError::conflict("policy_closed",
                                 "This policy version is already closed");
    }
    const Json::Value before = policyToJson(current[0]);

    PolicyInput merged;
    merged.merchantId = current[0]["merchant_id"].isNull()
                            ? std::string{}
                            : fieldStr(current[0]["merchant_id"]);
    merged.gatewayId = optJsonStr(current[0]["gateway_id"]);
    merged.scheduleType = fieldStr(current[0]["schedule_type"]);
    merged.intervalMinutes = current[0]["interval_minutes"].isNull()
                                 ? 0
                                 : current[0]["interval_minutes"].as<int>();
    merged.cronExpr = optJsonStr(current[0]["cron_expr"]);
    merged.cutoffTime = optJsonStr(current[0]["cutoff_time"]);
    merged.timezone = fieldStr(current[0]["timezone"]);
    merged.holdMinutes = current[0]["hold_minutes"].as<int>();
    merged.businessDayCalendar = fieldStr(current[0]["business_day_calendar"]);
    merged.enabled = current[0]["enabled"].as<bool>();
    if (!patch.scheduleType.empty()) merged.scheduleType = patch.scheduleType;
    if (patch.intervalMinutes > 0) merged.intervalMinutes = patch.intervalMinutes;
    if (!patch.cronExpr.empty()) merged.cronExpr = patch.cronExpr;
    if (!patch.cutoffTime.empty()) merged.cutoffTime = patch.cutoffTime;
    if (!patch.timezone.empty()) merged.timezone = patch.timezone;
    if (patch.holdMinutes != 0) merged.holdMinutes = patch.holdMinutes;
    if (!patch.businessDayCalendar.empty())
        merged.businessDayCalendar = patch.businessDayCalendar;
    merged.enabled = patch.enabled;
    validatePolicyInput(merged, true);

    const std::string effectiveFrom =
        patch.effectiveFrom.empty() ? std::string("now()") : patch.effectiveFrom;
    // Close the current version at the successor's effective_from, then
    // insert the successor (FR-7.8: history is never rewritten).
    co_await tx->execSqlCoro(
        "UPDATE settlement_policy SET effective_to = CASE WHEN $2 = 'now()'"
        " THEN now() ELSE $2::timestamptz END, updated_at = now()"
        " WHERE id = $1::uuid",
        policyId, effectiveFrom);
    auto rows = co_await tx->execSqlCoro(
        std::string("INSERT INTO settlement_policy (merchant_id, gateway_id,"
                    " schedule_type, interval_minutes, cron_expr, cutoff_time,"
                    " timezone, hold_minutes, business_day_calendar,"
                    " effective_from, enabled)"
                    " VALUES (CASE WHEN $1 = '' THEN NULL ELSE $1::uuid END,"
                    " CASE WHEN $2 = '' THEN NULL ELSE $2 END,"
                    " $3, CASE WHEN $4 = 0 THEN NULL ELSE $4 END,"
                    " CASE WHEN $5 = '' THEN NULL ELSE $5 END,"
                    " CASE WHEN $6 = '' THEN NULL ELSE $6::time END,"
                    " $7, $8, $9,"
                    " CASE WHEN $10 = 'now()' THEN now() ELSE $10::timestamptz END,"
                    " $11) RETURNING ") +
            kPolicyCols,
        merged.merchantId, merged.gatewayId, merged.scheduleType,
        merged.intervalMinutes, merged.cronExpr, merged.cutoffTime,
        merged.timezone, merged.holdMinutes, merged.businessDayCalendar,
        effectiveFrom, merged.enabled);
    Json::Value created = policyToJson(rows[0]);

    audit::AuditRecord rec =
        audit::forIdentity(ctx, "settlement.policy.update",
                           "settlement_policy", created["id"].asString());
    rec.beforeState = before;
    rec.afterState = created;
    rec.merchantId = merged.merchantId;
    rec.ipAddress = ipAddress;
    co_await audit::record(tx, rec);

    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("settlement_unavailable",
                                    "Policy update could not be committed");
    }
    co_return created;
}

drogon::Task<EvaluateResult> evaluateSettlements(const auth::IdentityCtx& actor,
                                                 const std::string& ipAddress) {
    EvaluateResult result;
    auto db = requireDb();
    const std::string windowEndEpoch =
        std::to_string(static_cast<long long>(std::time(nullptr)));

    audit::AuditRecord actorBase;
    if (!actor.subjectId.empty()) {
        actorBase = audit::forIdentity(actor, "", "", "");
    } else {
        actorBase.actorType = "system";
    }
    actorBase.ipAddress = ipAddress;

    auto merchants = co_await db->execSqlCoro(
        "SELECT DISTINCT merchant_id::text AS merchant_id FROM \"transaction\""
        " WHERE type = 'inflow' AND status = 'succeeded'"
        " AND settlement_state = 'pending'"
        " AND settlement_due_at IS NOT NULL AND settlement_due_at <= now()"
        " LIMIT 200");
    for (const auto& mrow : merchants) {
        const std::string merchantId = fieldStr(mrow["merchant_id"]);
        ++result.merchantsScanned;
        auto itemRows = co_await db->execSqlCoro(
            "SELECT id::text AS id, wallet_id::text AS wallet_id,"
            " COALESCE(rail_id,'') AS rail_id, currency, amount_minor, fee_minor,"
            " COALESCE(external_ref,'') AS external_ref"
            " FROM \"transaction\""
            " WHERE merchant_id = $1::uuid AND type = 'inflow'"
            " AND status = 'succeeded' AND settlement_state = 'pending'"
            " AND settlement_due_at IS NOT NULL AND settlement_due_at <= now()"
            " ORDER BY wallet_id, settlement_due_at, id LIMIT 1000",
            merchantId);
        if (itemRows.empty()) continue;

        std::vector<DueItem> items;
        std::set<std::string> rails;
        for (const auto& row : itemRows) {
            DueItem item;
            item.id = fieldStr(row["id"]);
            item.walletId = fieldStr(row["wallet_id"]);
            item.railId = fieldStr(row["rail_id"]);
            item.currency = fieldStr(row["currency"]);
            item.externalRef = fieldStr(row["external_ref"]);
            item.amount = row["amount_minor"].as<int64_t>();
            item.fee = row["fee_minor"].as<int64_t>();
            items.push_back(item);
            rails.insert(item.railId);
        }

        // Group by resolved policy (materializing the default row when the
        // merchant has no policy configured yet).
        std::map<std::string, std::vector<DueItem>> byPolicy;
        std::map<std::string, std::string> policyRail;
        for (const auto& rail : rails) {
            const payments::SettlementPolicy policy =
                co_await payments::loadSettlementPolicy(db, merchantId, rail);
            std::string policyId = policy.id;
            if (policyId.empty()) {
                policyId = co_await materializeDefaultPolicy(db, merchantId);
            }
            policyRail[policyId] = rail;
            for (const auto& item : items) {
                if (item.railId == rail) byPolicy[policyId].push_back(item);
            }
        }
        for (auto& [policyId, groupItems] : byPolicy) {
            GroupOutcome outcome;
            try {
                outcome = co_await processGroup(
                    db, merchantId, policyId, policyRail[policyId], groupItems,
                    windowEndEpoch, actorBase);
            } catch (const std::exception& e) {
                // e.g. a concurrent tick committed this item set first and
                // the unique idempotency key aborted us. Log and move on:
                // the next tick re-scans whatever is still pending.
                LOG_ERROR << "settlement group failed merchant=" << merchantId
                          << " policy=" << policyId << ": " << e.what();
                continue;
            }
            if (outcome.batchCreated && outcome.batchHeld) ++result.batchesHeld;
            else if (outcome.batchCreated) ++result.batchesReleased;
            result.itemsReleased += outcome.released;
            result.itemsHeld += outcome.held;
        }
    }
    co_return result;
}

drogon::Task<Json::Value> listBatches(const auth::IdentityCtx& ctx,
                                      const std::string& merchantIdOverride,
                                      const std::string& status,
                                      int limit,
                                      const std::string& cursorTs,
                                      const std::string& cursorId) {
    const std::string merchantId = readScope(ctx, merchantIdOverride);
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    auto db = requireDb();
    const std::string cursorTsBind =
        cursorTs.empty() ? std::string("infinity") : cursorTs;
    const std::string cursorIdBind =
        cursorId.empty() ? std::string("ffffffff-ffff-ffff-ffff-ffffffffffff")
                         : cursorId;
    auto rows = co_await db->execSqlCoro(
        "SELECT b.id::text AS id, b.merchant_id::text AS merchant_id,"
        " b.policy_id::text AS policy_id, p.schedule_type, p.gateway_id,"
        " b.window_start::text AS window_start, b.window_end::text AS window_end,"
        " b.gross_minor, b.fee_minor, b.net_minor, b.txn_count, b.status,"
        " b.hold_reason, b.approved_at::text AS approved_at,"
        " b.released_at::text AS released_at, b.created_at::text AS created_at"
        " FROM settlement_batch b JOIN settlement_policy p ON p.id = b.policy_id"
        " WHERE ($1 = '' OR b.merchant_id = $1::uuid)"
        " AND ($2 = '' OR b.status = $2)"
        " AND ($3 = 'infinity' OR (b.created_at, b.id) < ($3::timestamptz, $4::uuid))"
        " ORDER BY b.created_at DESC, b.id DESC LIMIT $5",
        merchantId, status, cursorTsBind, cursorIdBind,
        static_cast<int64_t>(limit + 1));
    Json::Value items(Json::arrayValue);
    const bool hasMore = static_cast<int>(rows.size()) > limit;
    const int take = hasMore ? limit : static_cast<int>(rows.size());
    for (int i = 0; i < take; ++i) {
        const auto& row = rows[i];
        Json::Value j;
        j["id"] = fieldStr(row["id"]);
        j["merchantId"] = fieldStr(row["merchant_id"]);
        j["policyId"] = fieldStr(row["policy_id"]);
        j["scheduleType"] = fieldStr(row["schedule_type"]);
        j["gatewayId"] = row["gateway_id"].isNull()
                             ? Json::nullValue
                             : Json::Value(fieldStr(row["gateway_id"]));
        j["windowStart"] = fieldStr(row["window_start"]);
        j["windowEnd"] = fieldStr(row["window_end"]);
        j["grossMinor"] = row["gross_minor"].as<int64_t>();
        j["feeMinor"] = row["fee_minor"].as<int64_t>();
        j["netMinor"] = row["net_minor"].as<int64_t>();
        j["txnCount"] = row["txn_count"].as<int>();
        j["status"] = fieldStr(row["status"]);
        j["holdReason"] = fieldStr(row["hold_reason"]);
        j["approvedAt"] = row["approved_at"].isNull()
                              ? Json::nullValue
                              : Json::Value(fieldStr(row["approved_at"]));
        j["releasedAt"] = row["released_at"].isNull()
                              ? Json::nullValue
                              : Json::Value(fieldStr(row["released_at"]));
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

drogon::Task<Json::Value> getBatch(const auth::IdentityCtx& ctx,
                                   const std::string& batchId) {
    if (!isUuidLike(batchId)) {
        throw ApiError::badRequest("invalid_batch_id", "Invalid batch id");
    }
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, merchant_id::text AS merchant_id,"
        " policy_id::text AS policy_id, window_start::text AS window_start,"
        " window_end::text AS window_end, gross_minor, fee_minor, net_minor,"
        " txn_count, status, hold_reason,"
        " approved_at::text AS approved_at, released_at::text AS released_at,"
        " created_at::text AS created_at"
        " FROM settlement_batch WHERE id = $1::uuid",
        batchId);
    if (rows.empty()) {
        throw ApiError::notFound("batch_not_found", "Settlement batch not found");
    }
    if (ctx.isMerchant() && fieldStr(rows[0]["merchant_id"]) != ctx.merchantId) {
        throw ApiError::notFound("batch_not_found", "Settlement batch not found");
    }
    Json::Value j;
    const auto& row = rows[0];
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["policyId"] = fieldStr(row["policy_id"]);
    j["windowStart"] = fieldStr(row["window_start"]);
    j["windowEnd"] = fieldStr(row["window_end"]);
    j["grossMinor"] = row["gross_minor"].as<int64_t>();
    j["feeMinor"] = row["fee_minor"].as<int64_t>();
    j["netMinor"] = row["net_minor"].as<int64_t>();
    j["txnCount"] = row["txn_count"].as<int>();
    j["status"] = fieldStr(row["status"]);
    j["holdReason"] = fieldStr(row["hold_reason"]);
    j["approvedAt"] = row["approved_at"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["approved_at"]));
    j["releasedAt"] = row["released_at"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["released_at"]));
    j["createdAt"] = fieldStr(row["created_at"]);

    auto itemRows = co_await db->execSqlCoro(
        "SELECT transaction_id::text AS transaction_id, gross_minor, fee_minor,"
        " net_minor, status, reason, created_at::text AS created_at"
        " FROM settlement_item WHERE batch_id = $1::uuid ORDER BY created_at, id",
        batchId);
    Json::Value items(Json::arrayValue);
    for (const auto& irow : itemRows) {
        Json::Value item;
        item["transactionId"] = fieldStr(irow["transaction_id"]);
        item["grossMinor"] = irow["gross_minor"].as<int64_t>();
        item["feeMinor"] = irow["fee_minor"].as<int64_t>();
        item["netMinor"] = irow["net_minor"].as<int64_t>();
        item["status"] = fieldStr(irow["status"]);
        item["reason"] = fieldStr(irow["reason"]);
        item["createdAt"] = fieldStr(irow["created_at"]);
        items.append(item);
    }
    j["items"] = items;
    co_return j;
}

}  // namespace magmapay::settlement
