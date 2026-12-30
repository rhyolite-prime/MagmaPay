#include "PaymentService.h"
#include "../auth/Crypto.h"
#include "../db/TransactionUtil.h"
#include "../compliance/KycService.h"
#include "../http/ServiceError.h"
#include "../../gateways/registry/GatewayRegistry.h"
#include "../../gateways/registry/GatewayRouter.h"
#include <drogon/drogon.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <optional>
#include <set>
#include <vector>

namespace magmapay::payments {
namespace {

// ---------------------------------------------------------------------------
// Pure helpers: fee + settlement scheduling
// ---------------------------------------------------------------------------

int64_t ceilToStep(int64_t t, int64_t step) {
    if (step <= 0) return t;
    const int64_t q = t / step;
    const int64_t rem = t % step;
    return rem == 0 ? t : (q + 1) * step;
}

struct Civil {
    int64_t year;
    int month;
    int day;
};

// Howard Hinnant's civil_from_days (days since 1970-01-01 -> y/m/d).
Civil civilFromDays(int64_t z) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;                        // [0, 146096]
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100); // [0, 365]
    const int64_t mp = (5 * doy + 2) / 153;                      // [0, 11]
    const int64_t d = doy - (153 * mp + 2) / 5 + 1;              // [1, 31]
    const int64_t m = mp < 10 ? mp + 3 : mp - 9;                 // [1, 12]
    y += (m <= 2);
    return {y, static_cast<int>(m), static_cast<int>(d)};
}

// Parses one cron field into a value set. Supports "*", "*/n", "a", "a-b",
// "a-b/n" and comma lists. Returns false on malformed input.
bool parseCronField(const std::string& spec, int lo, int hi, std::set<int>& out) {
    if (spec.empty()) return false;
    std::size_t pos = 0;
    while (pos <= spec.size()) {
        const std::size_t comma = spec.find(',', pos);
        const std::string token =
            spec.substr(pos, comma == std::string::npos ? std::string::npos
                                                        : comma - pos);
        if (token.empty()) return false;
        int step = 1;
        std::string range = token;
        const auto slash = token.find('/');
        if (slash != std::string::npos) {
            range = token.substr(0, slash);
            const std::string step_str = token.substr(slash + 1);
            if (step_str.empty() ||
                step_str.find_first_not_of("0123456789") != std::string::npos)
                return false;
            step = std::stoi(step_str);
            if (step <= 0) return false;
        }
        int a = lo;
        int b = hi;
        if (range == "*") {
            // a,b stay lo..hi
        } else if (range.find('-') != std::string::npos) {
            const auto dash = range.find('-');
            const std::string sa = range.substr(0, dash);
            const std::string sb = range.substr(dash + 1);
            if (sa.empty() || sb.empty() ||
                sa.find_first_not_of("0123456789") != std::string::npos ||
                sb.find_first_not_of("0123456789") != std::string::npos)
                return false;
            a = std::stoi(sa);
            b = std::stoi(sb);
        } else {
            if (range.find_first_not_of("0123456789") != std::string::npos)
                return false;
            a = b = std::stoi(range);
        }
        if (a < lo || b > hi || a > b) return false;
        for (int v = a; v <= b; v += step) out.insert(v);
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return !out.empty();
}

std::vector<std::string> splitSpaces(const std::string& s) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos < s.size()) {
        while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos])))
            ++pos;
        if (pos >= s.size()) break;
        const std::size_t end = s.find_first_of(" \t", pos);
        out.push_back(s.substr(pos, end == std::string::npos ? end : end - pos));
        if (end == std::string::npos) break;
        pos = end;
    }
    return out;
}

std::optional<int64_t> nextCronEpoch(const std::string& expr, int64_t after) {
    const auto fields = splitSpaces(expr);
    if (fields.size() != 5) return std::nullopt;
    std::set<int> minutes, hours, doms, months, dows;
    if (!parseCronField(fields[0], 0, 59, minutes) ||
        !parseCronField(fields[1], 0, 23, hours) ||
        !parseCronField(fields[2], 1, 31, doms) ||
        !parseCronField(fields[3], 1, 12, months) ||
        !parseCronField(fields[4], 0, 7, dows))
        return std::nullopt;
    if (dows.count(7)) dows.insert(0);  // 7 == Sunday == 0

    const int64_t start = (after / 60 + 1) * 60;
    constexpr int64_t kWindowSeconds = 8 * 24 * 3600;
    for (int64_t t = start; t <= start + kWindowSeconds; t += 60) {
        const int minute = static_cast<int>((t % 3600) / 60);
        if (!minutes.count(minute)) continue;
        const int hour = static_cast<int>((t / 3600) % 24);
        if (!hours.count(hour)) continue;
        const int64_t days = t / 86400;
        const Civil civil = civilFromDays(days);
        if (!months.count(civil.month)) continue;
        if (!doms.count(civil.day)) continue;
        // 1970-01-01 was Thursday; cron dow: Sunday=0.
        const int dow = static_cast<int>(((days % 7) + 7 + 4) % 7);
        if (!dows.count(dow)) continue;
        return t;
    }
    return std::nullopt;
}

bool parseCutoff(const std::string& text, int& hh, int& mm) {
    if (text.size() < 5) return false;
    auto two = [&](std::size_t pos, int& out) {
        if (pos + 2 > text.size() ||
            !std::isdigit(static_cast<unsigned char>(text[pos])) ||
            !std::isdigit(static_cast<unsigned char>(text[pos + 1])))
            return false;
        out = (text[pos] - '0') * 10 + (text[pos + 1] - '0');
        return true;
    };
    if (!two(0, hh) || text[2] != ':' || !two(3, mm)) return false;
    return hh <= 23 && mm <= 59;
}

}  // namespace

int64_t computeFeeMinor(int64_t amount_minor, int fee_bps) {
    if (amount_minor <= 0 || fee_bps <= 0) return 0;
    const __int128 product =
        static_cast<__int128>(amount_minor) * static_cast<__int128>(fee_bps);
    int64_t fee = static_cast<int64_t>((product + 5000) / 10000);
    if (fee > amount_minor) fee = amount_minor;
    return fee;
}

namespace {

// Advances an epoch to the next business day (Mon-Fri UTC; Africa/Accra is
// UTC) preserving the time of day. Weekday: epoch day 0 (1970-01-01) was a
// Thursday, so ((days % 7) + 4) mod 7 yields 0=Sunday..6=Saturday.
int64_t nextBusinessDayEpoch(int64_t epoch_s) {
    int64_t days = epoch_s >= 0 ? epoch_s / 86400 : -((-epoch_s + 86399) / 86400);
    int64_t dow = ((days % 7) + 7 + 4) % 7;  // 0=Sun .. 6=Sat
    if (dow == 6) return epoch_s + 2 * 86400;       // Saturday -> Monday
    if (dow == 0) return epoch_s + 86400;           // Sunday -> Monday
    return epoch_s;
}

}  // namespace

int64_t nextSettlementDueEpoch(const SettlementPolicy& policy, int64_t now_epoch_s) {
    const int64_t t = now_epoch_s + static_cast<int64_t>(policy.hold_minutes) * 60;
    int64_t due;
    if (policy.schedule_type == "interval") {
        const int64_t step =
            (policy.interval_minutes > 0 ? policy.interval_minutes : 120) * 60;
        due = ceilToStep(t, step);
    } else if (policy.schedule_type == "daily_cutoff") {
        int hh = 16, mm = 0;
        if (!parseCutoff(policy.cutoff_time, hh, mm)) {
            due = ceilToStep(t, 120 * 60);
        } else {
            const int64_t days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
            int64_t candidate = days * 86400 + hh * 3600 + mm * 60;
            if (candidate <= t) candidate += 86400;
            due = candidate;
        }
    } else if (policy.schedule_type == "cron") {
        if (auto next = nextCronEpoch(policy.cron_expr, t)) {
            due = *next;
        } else {
            due = ceilToStep(t, 120 * 60);
        }
    } else {
        due = t;  // immediate (T+0)
    }
    if (policy.business_day_calendar == "GH") {
        due = nextBusinessDayEpoch(due);
    }
    return due;
}

// ---------------------------------------------------------------------------
// DB helpers
// ---------------------------------------------------------------------------

namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

std::string optStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

bool isUuidLike(const std::string& s) {
    if (s.size() != 36) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-') return false;
        } else if (!std::isxdigit(static_cast<unsigned char>(s[i]))) {
            return false;
        }
    }
    return true;
}

int64_t nowEpochSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool isUniqueViolation(const drogon::orm::DrogonDbException& e) {
    const std::string msg = e.base().what();
    return msg.find("duplicate key") != std::string::npos ||
           msg.find("unique") != std::string::npos;
}

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("payment_unavailable",
                                    "Payment service unavailable");
    }
    return db;
}

constexpr const char* kPaymentCols =
    "id::text AS id, merchant_id::text AS merchant_id,"
    " wallet_id::text AS wallet_id, type, status, amount_minor, fee_minor,"
    " currency, rail_id, external_ref, customer_ref, payment_instruction,"
    " failure_code, counterparty_merchant_id::text AS counterparty_merchant_id,"
    " settlement_due_at::text AS settlement_due_at,"
    " available_at::text AS available_at, idempotency_key,"
    " created_at::text AS created_at, updated_at::text AS updated_at";

Json::Value paymentToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["walletId"] = fieldStr(row["wallet_id"]);
    j["type"] = fieldStr(row["type"]);
    j["status"] = fieldStr(row["status"]);
    j["amountMinor"] = row["amount_minor"].as<int64_t>();
    j["feeMinor"] = row["fee_minor"].as<int64_t>();
    j["currency"] = fieldStr(row["currency"]);
    j["railId"] = optStr(row["rail_id"]).empty()
                      ? Json::nullValue
                      : Json::Value(optStr(row["rail_id"]));
    j["externalRef"] = optStr(row["external_ref"]).empty()
                           ? Json::nullValue
                           : Json::Value(optStr(row["external_ref"]));
    j["customerRef"] = optStr(row["customer_ref"]).empty()
                           ? Json::nullValue
                           : Json::Value(optStr(row["customer_ref"]));
    j["paymentInstruction"] = optStr(row["payment_instruction"]).empty()
                                  ? Json::nullValue
                                  : Json::Value(optStr(row["payment_instruction"]));
    j["failureCode"] = optStr(row["failure_code"]).empty()
                           ? Json::nullValue
                           : Json::Value(optStr(row["failure_code"]));
    j["settlementDueAt"] = optStr(row["settlement_due_at"]).empty()
                               ? Json::nullValue
                               : Json::Value(optStr(row["settlement_due_at"]));
    j["availableAt"] = optStr(row["available_at"]).empty()
                           ? Json::nullValue
                           : Json::Value(optStr(row["available_at"]));
    j["idempotencyKey"] = fieldStr(row["idempotency_key"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    return j;
}

struct WalletRow {
    std::string id;
    int64_t available = 0;
    int64_t pending = 0;
};

drogon::Task<WalletRow> loadWalletForUpdate(const drogon::orm::DbClientPtr& db,
                                            const std::string& merchantId,
                                            const std::string& currency) {
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, available_minor, pending_minor FROM wallet"
        " WHERE merchant_id = $1::uuid AND currency = $2 FOR UPDATE",
        merchantId, currency);
    if (rows.empty()) {
        throw ApiError::notFound("wallet_not_found",
                                 "No wallet for this merchant/currency");
    }
    co_return WalletRow{fieldStr(rows[0]["id"]),
                        rows[0]["available_minor"].as<int64_t>(),
                        rows[0]["pending_minor"].as<int64_t>()};
}

// Most-specific enabled policy wins: merchant+rail > merchant > default+rail
// > default (see SQL ordering). Falls back to a 2-hour interval.
}  // namespace

// Exported (see PaymentService.h): shared with the Phase 6 settlement engine.
drogon::Task<SettlementPolicy> loadSettlementPolicy(
    const drogon::orm::DbClientPtr& db,
    const std::string& merchantId,
    const std::string& gatewayId) {
    SettlementPolicy policy;
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, schedule_type, interval_minutes, cron_expr,"
        " cutoff_time::text AS cutoff_time, timezone, hold_minutes,"
        " business_day_calendar"
        " FROM settlement_policy"
        " WHERE enabled"
        " AND (effective_from IS NULL OR effective_from <= now())"
        " AND (effective_to IS NULL OR effective_to > now())"
        " AND (merchant_id = $1::uuid OR merchant_id IS NULL)"
        " AND ($2 = '' OR gateway_id = $2 OR gateway_id IS NULL)"
        " ORDER BY (merchant_id IS NOT NULL) DESC,"
        " (gateway_id IS NOT NULL) DESC, effective_from DESC LIMIT 1",
        merchantId, gatewayId);
    if (rows.empty()) co_return policy;
    const auto& row = rows[0];
    policy.schedule_type = fieldStr(row["schedule_type"]);
    if (!row["interval_minutes"].isNull())
        policy.interval_minutes = row["interval_minutes"].as<int>();
    policy.cron_expr = optStr(row["cron_expr"]);
    policy.cutoff_time = optStr(row["cutoff_time"]);
    policy.timezone = optStr(row["timezone"]);
    if (policy.timezone.empty()) policy.timezone = "Africa/Accra";
    if (!row["hold_minutes"].isNull())
        policy.hold_minutes = row["hold_minutes"].as<int>();
    policy.id = fieldStr(row["id"]);
    policy.business_day_calendar = fieldStr(row["business_day_calendar"]);
    co_return policy;
}

namespace {

struct TxnRow {
    std::string id;
    std::string merchantId;
    std::string walletId;
    std::string status;
    std::string currency;
    std::string railId;
    std::string externalRef;
    int64_t amount = 0;
};

TxnRow txnFromRow(const drogon::orm::Row& row) {
    return {fieldStr(row["id"]),
            fieldStr(row["merchant_id"]),
            fieldStr(row["wallet_id"]),
            fieldStr(row["status"]),
            fieldStr(row["currency"]),
            optStr(row["rail_id"]),
            optStr(row["external_ref"]),
            row["amount_minor"].as<int64_t>()};
}

drogon::Task<void> insertOutbox(const drogon::orm::DbClientPtr& db,
                                const TxnRow& txn,
                                const std::string& event_type,
                                const Json::Value& payload) {
    Json::Value stored = Json::Value(Json::objectValue);
    stored["transactionId"] = txn.id;
    stored["merchantId"] = txn.merchantId;
    stored["railId"] = txn.railId;
    stored["externalRef"] = txn.externalRef;
    stored["amountMinor"] = txn.amount;
    stored["currency"] = txn.currency;
    for (auto it = payload.begin(); it != payload.end(); ++it) {
        stored[it.name()] = *it;
    }
    const std::string dedupeKey = event_type + ":" + txn.id;
    const std::string payloadText = stored.toStyledString();
    co_await db->execSqlCoro(
        "INSERT INTO outbox_event (merchant_id, aggregate_id, event_type,"
        " rail_id, external_ref, dedupe_key, payload)"
        " VALUES ($1::uuid, $2::uuid, $3, $4, $5, $6, $7::jsonb)"
        " ON CONFLICT (dedupe_key) DO NOTHING",
        txn.merchantId, txn.id, event_type, txn.railId, txn.externalRef,
        dedupeKey, payloadText);
}

// Posts the success credit for an inflow inside the caller's transaction.
// Caller must hold the transaction row lock (SELECT ... FOR UPDATE) and have
// verified the status transition is legal. Credits pending balance — or
// available when the settlement due instant has already been reached
// (T+0-like boundary) — and always stamps settlement_due_at.
drogon::Task<void> postInflowSuccess(const drogon::orm::DbClientPtr& db,
                                     const TxnRow& txn, int fee_bps,
                                     const SettlementPolicy& policy,
                                     int64_t now_epoch) {
    auto walletRows = co_await db->execSqlCoro(
        "SELECT id::text AS id, available_minor, pending_minor FROM wallet"
        " WHERE id = $1::uuid FOR UPDATE",
        txn.walletId);
    if (walletRows.empty()) {
        throw ApiError::unavailable("payment_unavailable",
                                    "Wallet disappeared during posting");
    }
    const int64_t available = walletRows[0]["available_minor"].as<int64_t>();
    const int64_t pending = walletRows[0]["pending_minor"].as<int64_t>();

    const int64_t fee = computeFeeMinor(txn.amount, fee_bps);
    const int64_t net = txn.amount - fee;
    const int64_t due = nextSettlementDueEpoch(policy, now_epoch);
    const bool credit_available = due <= now_epoch;

    co_await db->execSqlCoro(
        "UPDATE wallet SET pending_minor = pending_minor + $1,"
        " available_minor = available_minor + $2, version = version + 1,"
        " updated_at = now() WHERE id = $3::uuid",
        credit_available ? int64_t{0} : net, credit_available ? net : int64_t{0},
        txn.walletId);

    const int64_t total_after_gross = available + pending + txn.amount;
    const std::string ref = txn.externalRef;
    const std::string railKey = "inflow:" + txn.id + ":rail";
    const std::string grossKey = "inflow:" + txn.id + ":gross";
    const std::string feeKey = "inflow:" + txn.id + ":fee";
    const std::string feeIncomeKey = "inflow:" + txn.id + ":fee-income";

    co_await db->execSqlCoro(
        "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
        " transaction_id, direction, amount_minor, currency,"
        " balance_after_minor, reference, idempotency_key)"
        " VALUES ('rail_float', $1::uuid, NULL, $2::uuid, 'debit', $3, $4,"
        " NULL, $5, $6)",
        txn.merchantId, txn.id, txn.amount, txn.currency, ref, railKey);
    co_await db->execSqlCoro(
        "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
        " transaction_id, direction, amount_minor, currency,"
        " balance_after_minor, reference, idempotency_key)"
        " VALUES ('customer_wallet', $1::uuid, $2::uuid, $3::uuid, 'credit',"
        " $4, $5, $6, $7, $8)",
        txn.merchantId, txn.walletId, txn.id, txn.amount, txn.currency,
        total_after_gross, ref, grossKey);
    if (fee > 0) {
        co_await db->execSqlCoro(
            "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
            " transaction_id, direction, amount_minor, currency,"
            " balance_after_minor, reference, idempotency_key)"
            " VALUES ('customer_wallet', $1::uuid, $2::uuid, $3::uuid, 'debit',"
            " $4, $5, $6, $7, $8)",
            txn.merchantId, txn.walletId, txn.id, fee, txn.currency,
            total_after_gross - fee, ref, feeKey);
        co_await db->execSqlCoro(
            "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
            " transaction_id, direction, amount_minor, currency,"
            " balance_after_minor, reference, idempotency_key)"
            " VALUES ('fee_income', $1::uuid, NULL, $2::uuid, 'credit', $3,"
            " $4, NULL, $5, $6)",
            txn.merchantId, txn.id, fee, txn.currency, ref, feeIncomeKey);
    }

    const std::string settlementState =
        credit_available ? "available" : "pending";
    co_await db->execSqlCoro(
        "UPDATE \"transaction\" SET status = 'succeeded', fee_minor = $1,"
        " settlement_due_at = to_timestamp($2::bigint),"
        " available_at = to_timestamp($2::bigint), updated_at = now(),"
        " settlement_state = $4"
        " WHERE id = $3::uuid",
        fee, due, txn.id, settlementState);

    Json::Value payload;
    payload["feeMinor"] = fee;
    payload["settlementDueEpoch"] = due;
    payload["creditedAvailable"] = credit_available;
    co_await insertOutbox(db, txn, "payment.succeeded", payload);
}

std::string resolveMerchant(const auth::IdentityCtx& ctx,
                            const std::string& requested) {
    if (ctx.isMerchant()) return ctx.merchantId;
    return requested;
}

}  // namespace

drogon::Task<CreatePaymentResult> createPayment(const auth::IdentityCtx& ctx,
                                                CreatePaymentRequest req) {
    if (req.currency.empty()) req.currency = "GHS";
    const std::string merchantId = resolveMerchant(ctx, req.merchant_id);
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required for platform operators");
    }
    if (!isUuidLike(merchantId)) {
        throw ApiError::notFound("merchant_not_found", "Merchant not found");
    }
    if (req.idempotency_key.empty()) {
        throw ApiError::badRequest("idempotency_key_required",
                                   "Idempotency-Key header (or idempotencyKey) is required");
    }
    if (req.amount_minor <= 0) {
        throw ApiError::badRequest("invalid_amount",
                                   "amountMinor must be a positive integer (pesewas)");
    }
    if (req.customer_ref.empty()) {
        throw ApiError::badRequest("invalid_request", "customerRef is required");
    }
    // FR-16.1 KYC gate (before idempotency replay): rejected/suspended
    // merchants cannot collect.
    co_await compliance::requireKycGate(requireDb(), merchantId);

    const std::string requestHash = crypto::sha256Hex(
        merchantId + "|" + std::to_string(req.amount_minor) + "|" + req.currency +
        "|" + req.customer_ref + "|" + req.network + "|" + req.rail_preference +
        "|" + req.callback_url + "|" + req.redirect_url + "|" + req.description);

    auto db = requireDb();
    std::string txnId;
    bool replayAfterRace = false;  // set in the handler; lookup runs after it

    // Phase A: persist the pending payment (idempotency gate), commit.
    {
        auto tx = co_await db->newTransactionCoro();
        try {
            const WalletRow wallet =
                co_await loadWalletForUpdate(tx, merchantId, req.currency);
            auto existing = co_await tx->execSqlCoro(
                std::string("SELECT ") + kPaymentCols +
                    ", request_hash FROM \"transaction\""
                    " WHERE merchant_id = $1::uuid AND idempotency_key = $2",
                merchantId, req.idempotency_key);
            if (!existing.empty()) {
                if (optStr(existing[0]["request_hash"]) != requestHash) {
                    if (tx) tx->rollback();
                    throw ApiError::conflict(
                        "idempotency_conflict",
                        "Idempotency key already used with a different payload");
                }
                CreatePaymentResult replay;
                replay.payment = paymentToJson(existing[0]);
                replay.replayed = true;
                if (tx) tx->rollback();
                co_return replay;
            }
            const std::string walletId = wallet.id;
            auto inserted = co_await tx->execSqlCoro(
                "INSERT INTO \"transaction\" (merchant_id, wallet_id, type,"
                " status, amount_minor, fee_minor, currency, idempotency_key,"
                " request_hash, customer_ref)"
                " VALUES ($1::uuid, $2::uuid, 'inflow', 'pending', $3, 0, $4,"
                " $5, $6, $7) RETURNING id::text AS id",
                merchantId, walletId, req.amount_minor, req.currency,
                req.idempotency_key, requestHash, req.customer_ref);
            txnId = fieldStr(inserted[0]["id"]);
            db::CommitTransaction committer{std::move(tx)};
            if (!(co_await committer)) {
                throw ApiError::unavailable("payment_unavailable",
                                            "Payment could not be persisted");
            }
        } catch (const ApiError&) {
            throw;
        } catch (const drogon::orm::DrogonDbException& e) {
            if (tx) tx->rollback();
            if (!isUniqueViolation(e)) {
                LOG_ERROR << "createPayment insert failed: " << e.base().what();
                throw ApiError::unavailable("payment_unavailable",
                                            "Payment service unavailable");
            }
            // Lost a concurrent-insert race: replay the winner's row after
            // the handler (awaiting inside a catch block is ill-formed).
            replayAfterRace = true;
        }
    }
    if (replayAfterRace) {
        auto rows = co_await db->execSqlCoro(
            std::string("SELECT ") + kPaymentCols +
                ", request_hash FROM \"transaction\""
                " WHERE merchant_id = $1::uuid AND idempotency_key = $2",
            merchantId, req.idempotency_key);
        if (rows.empty()) {
            throw ApiError::unavailable("payment_unavailable",
                                        "Payment service unavailable");
        }
        if (optStr(rows[0]["request_hash"]) != requestHash) {
            throw ApiError::conflict(
                "idempotency_conflict",
                "Idempotency key already used with a different payload");
        }
        CreatePaymentResult replay;
        replay.payment = paymentToJson(rows[0]);
        replay.replayed = true;
        co_return replay;
    }

    // Phase B: route to a rail (outside any DB transaction).
    gateway::InflowRequest greq;
    greq.merchant_id = merchantId;
    greq.idempotency_key = req.idempotency_key;
    greq.amount_minor = req.amount_minor;
    greq.currency = req.currency;
    greq.customer_ref = req.customer_ref;
    greq.network = req.network;
    greq.callback_url = req.callback_url;
    greq.redirect_url = req.redirect_url;
    greq.description = req.description;

    gateway::InflowResult gres;
    std::string routeFailureCode;
    std::string routeFailureMessage;
    try {
        gres = co_await gateway::defaultRouter().executeInflow(
            greq, req.rail_preference);
    } catch (const gateway::GatewayError& e) {
        // Record only: persisting the failure awaits, which is ill-formed
        // inside a catch handler. Handled below.
        routeFailureCode = e.code();
        routeFailureMessage = e.what();
    }
    if (!routeFailureCode.empty()) {
        // Persist the failure for audit/support, then surface the error.
        try {
            co_await db->execSqlCoro(
                "UPDATE \"transaction\" SET status = 'failed', failure_code = $1,"
                " updated_at = now() WHERE id = $2::uuid",
                routeFailureCode, txnId);
        } catch (const std::exception& ex) {
            LOG_ERROR << "createPayment: could not mark txn " << txnId
                      << " failed: " << ex.what();
        }
        if (routeFailureCode == "no_route") {
            throw ApiError::unavailable("no_route",
                                        "No enabled gateway can collect this payment");
        }
        throw ApiError::badGateway(routeFailureCode, routeFailureMessage);
    }

    // Phase C: record rail outcome; post success credit when synchronous.
    int fee_bps = 0;
    if (auto adapter = gateway::GatewayRegistry::instance().get(gres.gateway_id)) {
        fee_bps = adapter->config().fee_bps;
    }
    const SettlementPolicy policy =
        co_await loadSettlementPolicy(db, merchantId, gres.gateway_id);
    {
        auto tx = co_await db->newTransactionCoro();
        try {
            auto rows = co_await tx->execSqlCoro(
                std::string("SELECT ") + kPaymentCols +
                    " FROM \"transaction\" WHERE id = $1::uuid FOR UPDATE",
                txnId);
            if (rows.empty()) {
                throw ApiError::unavailable("payment_unavailable",
                                            "Payment disappeared during initiation");
            }
            TxnRow txn = txnFromRow(rows[0]);
            txn.railId = gres.gateway_id;
            txn.externalRef = gres.external_ref;
            if (gres.status == gateway::CanonicalStatus::Success) {
                co_await postInflowSuccess(tx, txn, fee_bps, policy,
                                           nowEpochSeconds());
            } else if (gres.status == gateway::CanonicalStatus::Failed) {
                co_await tx->execSqlCoro(
                    "UPDATE \"transaction\" SET status = 'failed',"
                    " rail_id = $1, external_ref = $2, failure_code = 'provider_failed',"
                    " updated_at = now() WHERE id = $3::uuid",
                    gres.gateway_id, gres.external_ref, txnId);
            } else {
                co_await tx->execSqlCoro(
                    "UPDATE \"transaction\" SET rail_id = $1, external_ref = $2,"
                    " payment_instruction = $3, updated_at = now()"
                    " WHERE id = $4::uuid",
                    gres.gateway_id, gres.external_ref, gres.instruction, txnId);
            }
            db::CommitTransaction committer{std::move(tx)};
            if (!(co_await committer)) {
                LOG_ERROR << "createPayment: commit failed for txn " << txnId
                          << " rail_ref=" << gres.external_ref
                          << " (rail may have accepted; reconcile by reference)";
                throw ApiError::unavailable("payment_unavailable",
                                            "Payment outcome could not be recorded");
            }
        } catch (const ApiError&) {
            throw;
        } catch (const std::exception& e) {
            if (tx) tx->rollback();
            LOG_ERROR << "createPayment finalize failed: " << e.what();
            throw ApiError::unavailable("payment_unavailable",
                                        "Payment service unavailable");
        }
    }

    auto finalRows = co_await db->execSqlCoro(
        std::string("SELECT ") + kPaymentCols +
            " FROM \"transaction\" WHERE id = $1::uuid",
        txnId);
    CreatePaymentResult result;
    result.payment = paymentToJson(finalRows[0]);
    if (gres.status == gateway::CanonicalStatus::Failed) {
        throw ApiError::badGateway("provider_rejected",
                                   "Rail rejected payment initiation (transaction " +
                                       txnId + ")");
    }
    co_return result;
}

drogon::Task<Json::Value> getPayment(const auth::IdentityCtx& ctx,
                                     const std::string& payment_id) {
    if (!isUuidLike(payment_id)) {
        throw ApiError::notFound("payment_not_found", "Payment not found");
    }
    auto db = requireDb();
    try {
        const std::string scope =
            ctx.isMerchant() ? ctx.merchantId : std::string{};
        auto rows = co_await db->execSqlCoro(
            std::string("SELECT ") + kPaymentCols +
                " FROM \"transaction\""
                " WHERE id = $1::uuid AND type = 'inflow'"
                " AND ($2 = '' OR merchant_id = $2::uuid)",
            payment_id, scope);
        if (rows.empty()) {
            throw ApiError::notFound("payment_not_found", "Payment not found");
        }
        co_return paymentToJson(rows[0]);
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "getPayment failed: " << e.what();
        throw ApiError::unavailable("payment_unavailable",
                                    "Payment service unavailable");
    }
}

drogon::Task<Json::Value> listPayments(const auth::IdentityCtx& ctx,
                                       const std::string& merchant_id_param,
                                       const std::string& status, int limit,
                                       const std::string& cursor_ts,
                                       const std::string& cursor_id) {
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    const std::string merchantScope =
        ctx.isMerchant() ? ctx.merchantId : merchant_id_param;
    auto db = requireDb();
    try {
        // Empty cursor: PG infers $n::uuid/$n::timestamptz param types
        // at bind time and rejects '' before the $n = '' guard can
        // short-circuit. Infinity/max-uuid sentinels make the tuple
        // predicate always-true, i.e. first page.
        const std::string cursorTsBind =
            cursor_ts.empty() ? std::string("infinity") : cursor_ts;
        const std::string cursorIdBind =
            cursor_id.empty() ? std::string("ffffffff-ffff-ffff-ffff-ffffffffffff") : cursor_id;
        auto rows = co_await db->execSqlCoro(
            std::string("SELECT ") + kPaymentCols +
                " FROM \"transaction\""
                " WHERE type = 'inflow'"
                " AND ($1 = '' OR merchant_id = $1::uuid)"
                " AND ($2 = '' OR status = $2)"
                " AND ($3 = '' OR (created_at, id) < ($3::timestamptz, $4::uuid))"
                " ORDER BY created_at DESC, id DESC LIMIT $5",
            merchantScope, status, cursorTsBind, cursorIdBind,
            static_cast<int64_t>(limit + 1));
        Json::Value items(Json::arrayValue);
        const bool hasMore = static_cast<int>(rows.size()) > limit;
        const int take = hasMore ? limit : static_cast<int>(rows.size());
        for (int i = 0; i < take; ++i) items.append(paymentToJson(rows[i]));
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
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "listPayments failed: " << e.what();
        throw ApiError::unavailable("payment_unavailable",
                                    "Payment service unavailable");
    }
}

drogon::Task<WebhookApplyResult> applyWebhookOutcome(
    const std::string& gateway_id, const gateway::WebhookPayload& parsed) {
    WebhookApplyResult result;
    result.reason = "no_action";
    if (parsed.external_ref.empty()) {
        result.reason = "missing_external_ref";
        co_return result;
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    try {
        auto rows = co_await tx->execSqlCoro(
            std::string("SELECT ") + kPaymentCols +
                " FROM \"transaction\""
                " WHERE rail_id = $1 AND (external_ref = $2 OR idempotency_key = $2)"
                " ORDER BY (external_ref = $2) DESC LIMIT 1 FOR UPDATE",
            gateway_id, parsed.external_ref);
        if (rows.empty()) {
            if (tx) tx->rollback();
            result.reason = "transaction_not_found";
            co_return result;
        }
        const TxnRow txn = txnFromRow(rows[0]);
        result.transaction_id = txn.id;
        result.status = txn.status;

        const bool terminal_success = txn.status == "succeeded";
        const bool terminal_failed = txn.status == "failed";

        if (parsed.status_hint == gateway::CanonicalStatus::Success) {
            if (txn.status == "pending" || txn.status == "expired") {
                int fee_bps = 0;
                if (auto adapter =
                        gateway::GatewayRegistry::instance().get(gateway_id)) {
                    fee_bps = adapter->config().fee_bps;
                }
                const SettlementPolicy policy =
                    co_await loadSettlementPolicy(tx, txn.merchantId, gateway_id);
                co_await postInflowSuccess(tx, txn, fee_bps, policy,
                                           nowEpochSeconds());
                db::CommitTransaction committer{std::move(tx)};
                if (!(co_await committer)) {
                    throw ApiError::unavailable("webhook_unavailable",
                                                "Webhook outcome could not be applied");
                }
                result.applied = true;
                result.status = "succeeded";
                result.reason = "credited";
                co_return result;
            }
            if (tx) tx->rollback();
            result.duplicate = terminal_success;
            result.reason =
                terminal_success ? "already_succeeded" : "terminal_state";
            co_return result;
        }

        if (parsed.status_hint == gateway::CanonicalStatus::Failed) {
            if (txn.status == "pending") {
                co_await tx->execSqlCoro(
                    "UPDATE \"transaction\" SET status = 'failed',"
                    " failure_code = 'provider_failed', updated_at = now()"
                    " WHERE id = $1::uuid",
                    txn.id);
                Json::Value payload;
                payload["failureCode"] = "provider_failed";
                co_await insertOutbox(tx, txn, "payment.failed", payload);
                db::CommitTransaction committer{std::move(tx)};
                if (!(co_await committer)) {
                    throw ApiError::unavailable("webhook_unavailable",
                                                "Webhook outcome could not be applied");
                }
                result.applied = true;
                result.status = "failed";
                result.reason = "marked_failed";
                co_return result;
            }
            if (tx) tx->rollback();
            result.duplicate = terminal_failed || terminal_success;
            result.reason = txn.status == "expired" ? "already_expired"
                                                    : "terminal_state";
            co_return result;
        }

        // Pending/Unknown/Reversed/Expired hints: acknowledgement only.
        if (tx) tx->rollback();
        result.reason = "no_action_for_hint";
        co_return result;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        if (tx) tx->rollback();
        LOG_ERROR << "applyWebhookOutcome failed: " << e.what();
        throw ApiError::unavailable("webhook_unavailable",
                                    "Webhook processing unavailable");
    }
}

drogon::Task<int64_t> expireStalePayments(int64_t ttl_seconds) {
    if (ttl_seconds <= 0) ttl_seconds = 1800;
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    try {
        auto rows = co_await tx->execSqlCoro(
            std::string("SELECT ") + kPaymentCols +
                " FROM \"transaction\""
                " WHERE type = 'inflow' AND status = 'pending'"
                " AND created_at < now() - $1::bigint * interval '1 second'"
                " ORDER BY created_at ASC LIMIT 500 FOR UPDATE SKIP LOCKED",
            ttl_seconds);
        int64_t count = 0;
        for (const auto& row : rows) {
            const TxnRow txn = txnFromRow(row);
            co_await tx->execSqlCoro(
                "UPDATE \"transaction\" SET status = 'expired',"
                " failure_code = 'timeout', updated_at = now()"
                " WHERE id = $1::uuid",
                txn.id);
            Json::Value payload;
            payload["failureCode"] = "timeout";
            payload["ttlSeconds"] = ttl_seconds;
            co_await insertOutbox(tx, txn, "payment.expired", payload);
            ++count;
        }
        bool committedAll = true;
        if (count > 0) {
            db::CommitTransaction committer{std::move(tx)};
            committedAll = co_await committer;
        }
        if (!committedAll) {
            throw ApiError::unavailable("payment_unavailable",
                                        "Expiry sweep could not commit");
        }
        if (count == 0) if (tx) tx->rollback();
        if (count > 0) {
            LOG_INFO << "expireStalePayments: expired " << count << " payment(s)";
        }
        co_return count;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        if (tx) tx->rollback();
        LOG_ERROR << "expireStalePayments failed: " << e.what();
        throw ApiError::unavailable("payment_unavailable",
                                    "Payment service unavailable");
    }
}

}  // namespace magmapay::payments
