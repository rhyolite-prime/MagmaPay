#include "PayoutService.h"
#include "BeneficiaryService.h"
#include "../auth/Crypto.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include "../compliance/KycPolicy.h"
#include "../compliance/KycService.h"
#include "../compliance/ScreeningService.h"
#include "../ledger/LedgerService.h"
#include "../../gateways/registry/GatewayRegistry.h"
#include "../../gateways/registry/GatewayRouter.h"
#include <drogon/drogon.h>
#include <chrono>
#include <cctype>
#include <optional>

namespace magmapay::payments {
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
        throw ApiError::unavailable("payout_unavailable",
                                    "Payout service unavailable");
    }
    return db;
}

constexpr const char* kPayoutCols =
    "id::text AS id, merchant_id::text AS merchant_id,"
    " wallet_id::text AS wallet_id, type, status, amount_minor, fee_minor,"
    " currency, rail_id, external_ref, customer_ref, payment_instruction,"
    " failure_code, counterparty_merchant_id::text AS counterparty_merchant_id,"
    " payout_batch_id::text AS payout_batch_id,"
    " beneficiary_id::text AS beneficiary_id, destination_type,"
    " destination_ref, destination_network, destination_bank_code,"
    " beneficiary_name, payout_attempts,"
    " settlement_due_at::text AS settlement_due_at,"
    " available_at::text AS available_at, idempotency_key,"
    " created_at::text AS created_at, updated_at::text AS updated_at";

struct PayoutRow {
    std::string id;
    std::string merchantId;
    std::string walletId;
    std::string status;
    std::string currency;
    std::string railId;
    std::string externalRef;
    int64_t amount = 0;
    int64_t fee = 0;
    int payoutAttempts = 0;
};

PayoutRow payoutFromRow(const drogon::orm::Row& row) {
    return {fieldStr(row["id"]),
            fieldStr(row["merchant_id"]),
            fieldStr(row["wallet_id"]),
            fieldStr(row["status"]),
            fieldStr(row["currency"]),
            optStr(row["rail_id"]),
            optStr(row["external_ref"]),
            row["amount_minor"].as<int64_t>(),
            row["fee_minor"].as<int64_t>(),
            row["payout_attempts"].isNull() ? 0 : row["payout_attempts"].as<int>()};
}

Json::Value payoutToJson(const drogon::orm::Row& row) {
    auto optJson = [](const drogon::orm::Field& f) -> Json::Value {
        const std::string v = optStr(f);
        return v.empty() ? Json::nullValue : Json::Value(v);
    };
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["walletId"] = fieldStr(row["wallet_id"]);
    j["type"] = fieldStr(row["type"]);
    j["status"] = fieldStr(row["status"]);
    j["amountMinor"] = row["amount_minor"].as<int64_t>();
    j["feeMinor"] = row["fee_minor"].as<int64_t>();
    j["currency"] = fieldStr(row["currency"]);
    j["railId"] = optJson(row["rail_id"]);
    j["externalRef"] = optJson(row["external_ref"]);
    j["counterpartyMerchantId"] = optJson(row["counterparty_merchant_id"]);
    j["payoutBatchId"] = optJson(row["payout_batch_id"]);
    j["beneficiaryId"] = optJson(row["beneficiary_id"]);
    j["destinationType"] = optJson(row["destination_type"]);
    j["destinationRef"] = optJson(row["destination_ref"]);
    j["network"] = optJson(row["destination_network"]);
    j["bankCode"] = optJson(row["destination_bank_code"]);
    j["beneficiaryName"] = optJson(row["beneficiary_name"]);
    j["payoutAttempts"] = row["payout_attempts"].isNull()
                               ? 0
                               : row["payout_attempts"].as<int>();
    j["failureCode"] = optJson(row["failure_code"]);
    j["idempotencyKey"] = fieldStr(row["idempotency_key"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    return j;
}

std::string resolveMerchant(const auth::IdentityCtx& ctx,
                            const std::string& requested) {
    if (ctx.isMerchant()) return ctx.merchantId;
    return requested;
}

std::string payoutRequestHash(const std::string& merchantId,
                              const CreatePayoutRequest& req,
                              const std::string& resolvedRef) {
    return crypto::sha256Hex(merchantId + "|" + std::to_string(req.amount_minor) +
                             "|" + req.currency + "|" + req.destination_type +
                             "|" + resolvedRef + "|" + req.beneficiary_name +
                             "|" + req.network + "|" + req.bank_code + "|" +
                             req.rail_preference + "|" + req.description + "|" +
                             req.beneficiary_id);
}

struct ResolvedDestination {
    std::string type;
    std::string ref;          // normalized destination (or merchant_code)
    std::string name;
    std::string network;
    std::string bankCode;
    std::string beneficiaryId;
    std::string receiverMerchantId;  // internal only
};

drogon::Task<ResolvedDestination> resolveDestination(
    const std::string& merchantId, const CreatePayoutRequest& req) {
    ResolvedDestination out;
    out.beneficiaryId = req.beneficiary_id;
    if (!req.beneficiary_id.empty()) {
        auto saved = co_await beneficiaries::findActive(merchantId, req.beneficiary_id);
        if (!saved) {
            throw ApiError::notFound("beneficiary_not_found",
                                     "Beneficiary not found or disabled");
        }
        out.type = saved->type;
        out.ref = saved->destinationRef;
        out.name = saved->name;
        out.network = saved->network;
        out.bankCode = saved->bankCode;
        if (out.type == "internal") {
            auto rows = co_await requireDb()->execSqlCoro(
                "SELECT id::text AS id, status FROM merchant"
                " WHERE merchant_code = $1",
                out.ref);
            if (rows.empty() || fieldStr(rows[0]["status"]) != "active") {
                throw ApiError::badRequest(
                    "invalid_beneficiary",
                    "Saved internal beneficiary merchant is not active");
            }
            out.receiverMerchantId = fieldStr(rows[0]["id"]);
            if (out.receiverMerchantId == merchantId) {
                throw ApiError::badRequest("invalid_beneficiary",
                                           "Cannot pay yourself internally");
            }
        }
        co_return out;
    }
    out.type = req.destination_type;
    out.name = req.beneficiary_name;
    out.network = req.network;
    out.bankCode = req.bank_code;
    if (out.type == "wallet") {
        std::string normalized, network;
        if (!beneficiaries::normalizeMsisdn(req.destination_ref, normalized,
                                            network)) {
            throw ApiError::badRequest(
                "invalid_beneficiary",
                "destinationRef is not a valid Ghana mobile-money number");
        }
        if (out.name.empty()) {
            throw ApiError::badRequest("invalid_beneficiary",
                                       "beneficiaryName is required");
        }
        out.ref = normalized;
        out.network = network;
    } else if (out.type == "bank") {
        const std::string account =
            beneficiaries::normalizeBankAccount(req.destination_ref);
        if (account.empty()) {
            throw ApiError::badRequest(
                "invalid_beneficiary",
                "destinationRef must be a bank account number (8-20 digits)");
        }
        if (out.bankCode.empty()) {
            throw ApiError::badRequest("invalid_beneficiary",
                                       "bankCode is required for bank payouts");
        }
        if (out.name.empty()) {
            throw ApiError::badRequest("invalid_beneficiary",
                                       "beneficiaryName is required");
        }
        out.ref = account;
    } else if (out.type == "internal") {
        std::string code;
        for (char c : req.destination_ref) {
            if (c != ' ') code.push_back(static_cast<char>(std::tolower(c)));
        }
        auto rows = co_await requireDb()->execSqlCoro(
            "SELECT id::text AS id, status FROM merchant WHERE merchant_code = $1",
            code);
        if (rows.empty() || fieldStr(rows[0]["status"]) != "active") {
            throw ApiError::badRequest(
                "invalid_beneficiary",
                "destinationRef is not an active MagmaPay merchant code");
        }
        out.receiverMerchantId = fieldStr(rows[0]["id"]);
        if (out.receiverMerchantId == merchantId) {
            throw ApiError::badRequest("invalid_beneficiary",
                                       "Cannot pay yourself internally");
        }
        out.ref = code;
        out.network.clear();
    } else {
        throw ApiError::badRequest("invalid_beneficiary",
                                   "destinationType must be bank, wallet or internal");
    }
    co_return out;
}

// Most-specific limit row wins (rail-specific before all-rails).
drogon::Task<void> checkLimits(const drogon::orm::DbClientPtr& db,
                               const std::string& merchantId,
                               const std::string& railId, const std::string& kind,
                               int64_t amount) {
    auto rows = co_await db->execSqlCoro(
        "SELECT daily_limit_minor, per_txn_max_minor FROM merchant_limit"
        " WHERE merchant_id = $1::uuid AND kind = $2"
        " AND ($3 = '' OR rail_id = $3 OR rail_id IS NULL)"
        " ORDER BY (rail_id IS NOT NULL) DESC LIMIT 1",
        merchantId, kind, railId);
    int64_t perTxn = -1;
    int64_t daily = -1;
    if (!rows.empty()) {
        if (!rows[0]["per_txn_max_minor"].isNull()) {
            perTxn = rows[0]["per_txn_max_minor"].as<int64_t>();
        }
        if (!rows[0]["daily_limit_minor"].isNull()) {
            daily = rows[0]["daily_limit_minor"].as<int64_t>();
        }
    }
    if (perTxn < 0 || daily < 0) {
        // FR-2.4: risk-tier defaults fill any unset field. Unapproved KYC
        // is capped at individual-tier limits (see KycPolicy).
        auto mrows = co_await db->execSqlCoro(
            "SELECT tier, kyc_status FROM merchant WHERE id = $1::uuid",
            merchantId);
        if (!mrows.empty()) {
            const compliance::TierLimits defs = compliance::tierLimitDefaults(
                fieldStr(mrows[0]["tier"]),
                fieldStr(mrows[0]["kyc_status"]) == "approved");
            if (perTxn < 0) perTxn = defs.perTxnMaxMinor;
            if (daily < 0) daily = defs.dailyMinor;
        }
    }
    if (perTxn > 0 && amount > perTxn) {
        throw ApiError::conflict("per_transaction_limit_exceeded",
                                 "Amount exceeds the per-transaction limit");
    }
    if (daily > 0) {
        // Africa/Accra is UTC year-round, so date_trunc on now() matches the
        // local business day. Money-out today = payout+transfer rows that
        // are pending/processing/succeeded (reversed/failed returned funds
        // do not consume the limit).
        auto spent = co_await db->execSqlCoro(
            "SELECT COALESCE(SUM(amount_minor), 0)::bigint AS spent"
            " FROM \"transaction\""
            " WHERE merchant_id = $1::uuid"
            " AND type IN ('payout','transfer')"
            " AND status IN ('pending','processing','succeeded')"
            " AND created_at >= date_trunc('day', now())",
            merchantId);
        const int64_t spent_today = spent[0]["spent"].as<int64_t>();
        if (spent_today + amount > daily) {
            throw ApiError::conflict("daily_limit_exceeded",
                                     "Amount exceeds the daily limit");
        }
    }
}

struct FloatRow {
    std::string id;
    int64_t balance = 0;
};

drogon::Task<std::optional<FloatRow>> lockFloatAccount(
    const drogon::orm::DbClientPtr& db, const std::string& gatewayId) {
    if (gatewayId.empty()) co_return std::nullopt;
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, balance_minor FROM safeguarding_account"
        " WHERE bank_ref = $1 AND account_type = 'rail_float'"
        " AND status = 'active' FOR UPDATE",
        std::string("rail-float-") + gatewayId);
    if (rows.empty()) co_return std::nullopt;
    co_return FloatRow{fieldStr(rows[0]["id"]),
                       rows[0]["balance_minor"].as<int64_t>()};
}

drogon::Task<void> insertPayoutOutbox(const drogon::orm::DbClientPtr& db,
                                       const PayoutRow& txn,
                                      const std::string& event_type,
                                      const Json::Value& payload) {
    Json::Value stored = Json::Value(Json::objectValue);
    stored["transactionId"] = txn.id;
    stored["merchantId"] = txn.merchantId;
    stored["railId"] = txn.railId;
    stored["externalRef"] = txn.externalRef;
    stored["amountMinor"] = txn.amount;
    stored["feeMinor"] = txn.fee;
    stored["currency"] = txn.currency;
    for (auto it = payload.begin(); it != payload.end(); ++it) {
        stored[it.name()] = *it;
    }
    const std::optional<std::string> railIdArg =
        txn.railId.empty() ? std::optional<std::string>{}
                           : std::optional<std::string>{txn.railId};
    const std::string dedupeKey = event_type + ":" + txn.id;
    const std::string payloadText = stored.toStyledString();
    co_await db->execSqlCoro(
        "INSERT INTO outbox_event (merchant_id, aggregate_id, event_type,"
        " rail_id, external_ref, dedupe_key, payload)"
        " VALUES ($1::uuid, $2::uuid, $3, $4, $5, $6, $7::jsonb)"
        " ON CONFLICT (dedupe_key) DO NOTHING",
        txn.merchantId, txn.id, event_type, railIdArg, txn.externalRef,
        dedupeKey, payloadText);
}

// Compensating reversal of a payout reserve (FR-5.6). Caller holds the
// transaction row lock. Restores wallet available (amount+fee), credits the
// rail float back, returns fee income, refunds the safeguarding float.
drogon::Task<void> reversePayoutEntries(const drogon::orm::DbClientPtr& db,
                                        const PayoutRow& txn,
                                        const std::string& final_status,
                                        const std::string& failure_code) {
    auto walletRows = co_await db->execSqlCoro(
        "SELECT available_minor FROM wallet WHERE id = $1::uuid FOR UPDATE",
        txn.walletId);
    const int64_t available_before = walletRows[0]["available_minor"].as<int64_t>();
    co_await db->execSqlCoro(
        "UPDATE wallet SET available_minor = available_minor + $1,"
        " version = version + 1, updated_at = now() WHERE id = $2::uuid",
        txn.amount + txn.fee, txn.walletId);

    const std::string base = "payout:" + txn.id;
    const std::string revRailKey = base + ":rev-rail";
    co_await db->execSqlCoro(
        "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
        " transaction_id, direction, amount_minor, currency, balance_after_minor,"
        " reference, idempotency_key)"
        " VALUES ('rail_float', $1::uuid, NULL, $2::uuid, 'debit', $3, $4, NULL,"
        " $5, $6)",
        txn.merchantId, txn.id, txn.amount, txn.currency, txn.externalRef,
        revRailKey);
    const std::string revAmountKey = base + ":rev-amount";
    co_await db->execSqlCoro(
        "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
        " transaction_id, direction, amount_minor, currency, balance_after_minor,"
        " reference, idempotency_key)"
        " VALUES ('customer_wallet', $1::uuid, $2::uuid, $3::uuid, 'credit',"
        " $4, $5, $6, $7, $8)",
        txn.merchantId, txn.walletId, txn.id, txn.amount, txn.currency,
        available_before + txn.amount, txn.externalRef, revAmountKey);
    if (txn.fee > 0) {
        const std::string revFeeIncomeKey = base + ":rev-fee-income";
        const std::string revFeeKey = base + ":rev-fee";
        co_await db->execSqlCoro(
            "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
            " transaction_id, direction, amount_minor, currency,"
            " balance_after_minor, reference, idempotency_key)"
            " VALUES ('fee_income', $1::uuid, NULL, $2::uuid, 'debit', $3, $4,"
            " NULL, $5, $6)",
            txn.merchantId, txn.id, txn.fee, txn.currency, txn.externalRef,
            revFeeIncomeKey);
        co_await db->execSqlCoro(
            "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
            " transaction_id, direction, amount_minor, currency,"
            " balance_after_minor, reference, idempotency_key)"
            " VALUES ('customer_wallet', $1::uuid, $2::uuid, $3::uuid, 'credit',"
            " $4, $5, $6, $7, $8)",
            txn.merchantId, txn.walletId, txn.id, txn.fee, txn.currency,
            available_before + txn.amount + txn.fee, txn.externalRef,
            revFeeKey);
    }
    if (auto floatRow = co_await lockFloatAccount(db, txn.railId)) {
        co_await db->execSqlCoro(
            "UPDATE safeguarding_account SET balance_minor = balance_minor + $1,"
            " updated_at = now() WHERE id = $2::uuid",
            txn.amount, floatRow->id);
    }
    co_await db->execSqlCoro(
        "UPDATE \"transaction\" SET status = $1, failure_code = $2,"
        " updated_at = now() WHERE id = $3::uuid",
        final_status, failure_code, txn.id);
    Json::Value payload;
    payload["failureCode"] = failure_code;
    co_await insertPayoutOutbox(db, txn,
                                final_status == "reversed" ? "payout.reversed"
                                                           : "payout.failed",
                                payload);
}

drogon::Task<void> finalizePayoutSuccess(const drogon::orm::DbClientPtr& db,
                                         const PayoutRow& txn) {
    co_await db->execSqlCoro(
        "UPDATE \"transaction\" SET status = 'succeeded', updated_at = now()"
        " WHERE id = $1::uuid",
        txn.id);
    Json::Value payload;
    payload["feeMinor"] = txn.fee;
    co_await insertPayoutOutbox(db, txn, "payout.succeeded", payload);
}

}  // namespace

drogon::Task<CreatePayoutResult> createPayout(const auth::IdentityCtx& ctx,
                                              CreatePayoutRequest req) {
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
    // FR-16.1 KYC gate: rejected/suspended merchants cannot pay out.
    co_await compliance::requireKycGate(requireDb(), merchantId);
    const ResolvedDestination dest = co_await resolveDestination(merchantId, req);
    // FR-16.2 sanctions/PEP screening of the beneficiary name. Runs on the
    // plain client so the result + alert persist even when blocked.
    if (!dest.name.empty()) {
        const auto outcome = co_await compliance::screenName(
            requireDb(), merchantId, "beneficiary_name", dest.name, dest.name,
            "");
        if (outcome.decision == "blocked") {
            throw ApiError::conflict(
                "payout_screened",
                "Beneficiary screened out: sanctions match (" +
                    outcome.source + ": " + outcome.matchedName + ")");
        }
    }
    const std::string requestHash = payoutRequestHash(merchantId, req, dest.ref);
    auto db = requireDb();

    // --- Internal destination: instant ledger transfer (FR-6) ---
    if (dest.type == "internal") {
        auto existing = co_await db->execSqlCoro(
            std::string("SELECT ") + kPayoutCols +
                ", request_hash FROM \"transaction\""
                " WHERE merchant_id = $1::uuid AND idempotency_key = $2",
            merchantId, req.idempotency_key);
        if (!existing.empty()) {
            if (optStr(existing[0]["request_hash"]) != requestHash) {
                throw ApiError::conflict(
                    "idempotency_conflict",
                    "Idempotency key already used with a different payload");
            }
            CreatePayoutResult replay;
            replay.payout = payoutToJson(existing[0]);
            replay.replayed = true;
            co_return replay;
        }
        co_await checkLimits(db, merchantId, "", "transfer", req.amount_minor);
        auto senderWallet = co_await db->execSqlCoro(
            "SELECT id::text AS id FROM wallet"
            " WHERE merchant_id = $1::uuid AND currency = $2",
            merchantId, req.currency);
        if (senderWallet.empty()) {
            throw ApiError::notFound("wallet_not_found",
                                     "No wallet for this merchant/currency");
        }
        auto receiverWallet = co_await db->execSqlCoro(
            "SELECT id::text AS id FROM wallet"
            " WHERE merchant_id = $1::uuid AND currency = $2",
            dest.receiverMerchantId, req.currency);
        if (receiverWallet.empty()) {
            throw ApiError::notFound("wallet_not_found",
                                     "Receiver has no wallet in this currency");
        }
        ledger::TransferRequest transfer;
        transfer.idempotencyKey = "payout:" + req.idempotency_key;
        transfer.fromWalletId = fieldStr(senderWallet[0]["id"]);
        transfer.toWalletId = fieldStr(receiverWallet[0]["id"]);
        transfer.amountMinor = req.amount_minor;
        transfer.currency = req.currency;
        transfer.reference = req.description;
        auto tres = co_await ledger::transferInternal(ctx, std::move(transfer));
        bool internalReplayRace = false;  // handler sets it; lookup runs after
        try {
            const std::string senderWalletId = fieldStr(senderWallet[0]["id"]);
            const std::optional<std::string> beneficiaryIdArg =
                dest.beneficiaryId.empty()
                    ? std::optional<std::string>{}
                    : std::optional<std::string>{dest.beneficiaryId};
            const std::optional<std::string> payoutBatchIdArg =
                req.payout_batch_id.empty()
                    ? std::optional<std::string>{}
                    : std::optional<std::string>{req.payout_batch_id};
            auto inserted = co_await db->execSqlCoro(
                std::string("INSERT INTO \"transaction\" (merchant_id, wallet_id,"
                            " type, status, amount_minor, fee_minor, currency,"
                            " idempotency_key, request_hash, customer_ref,"
                            " counterparty_merchant_id, external_ref,"
                            " destination_type, destination_ref, beneficiary_name,"
                            " beneficiary_id, payout_batch_id)"
                            " VALUES ($1::uuid, $2::uuid, 'payout', 'succeeded',"
                            " $3, 0, $4, $5, $6, $7, $8::uuid, $9, 'internal',"
                            " $10, $11, $12::uuid, $13::uuid)"
                            " RETURNING ") +
                    kPayoutCols,
                merchantId, senderWalletId, req.amount_minor, req.currency,
                req.idempotency_key, requestHash, dest.ref,
                dest.receiverMerchantId, tres.transactionId, dest.ref, dest.name,
                beneficiaryIdArg, payoutBatchIdArg);
            CreatePayoutResult out;
            out.payout = payoutToJson(inserted[0]);
            out.replayed = tres.replayed;
            co_return out;
        } catch (const drogon::orm::DrogonDbException& e) {
            if (!isUniqueViolation(e)) throw;
            internalReplayRace = true;  // no awaiting inside the handler
        }
        if (internalReplayRace) {
            auto rows = co_await db->execSqlCoro(
                std::string("SELECT ") + kPayoutCols +
                    " FROM \"transaction\""
                    " WHERE merchant_id = $1::uuid AND idempotency_key = $2",
                merchantId, req.idempotency_key);
            CreatePayoutResult replay;
            replay.payout = payoutToJson(rows[0]);
            replay.replayed = true;
            co_return replay;
        }
    }

    // --- Rail payout: reserve debit, worker dispatches (FR-5.5) ---
    const gateway::GatewayCapability capability =
        dest.type == "wallet" ? gateway::GatewayCapability::PayoutToWallet
                              : gateway::GatewayCapability::PayoutToBank;
    gateway::RouteRequest route;
    route.capability = capability;
    route.direction = gateway::Direction::Out;
    route.currency = req.currency;
    route.amount_minor = req.amount_minor;
    route.preferred_gateway = req.rail_preference;
    const auto ranked = gateway::defaultRouter().rank(route);
    if (ranked.empty()) {
        throw ApiError::unavailable(
            "no_route", "No enabled gateway can pay out in " + req.currency);
    }
    const auto& intended = ranked[0]->config();
    const std::string intendedId = intended.id;
    const int64_t fee = computeFeeMinor(req.amount_minor, intended.fee_bps);

    bool payoutReplayRace = false;  // handler sets it; lookup runs after
    auto tx = co_await db->newTransactionCoro();
    try {
        auto walletRows = co_await tx->execSqlCoro(
            "SELECT id::text AS id, available_minor FROM wallet"
            " WHERE merchant_id = $1::uuid AND currency = $2 FOR UPDATE",
            merchantId, req.currency);
        if (walletRows.empty()) {
            if (tx) tx->rollback();
            throw ApiError::notFound("wallet_not_found",
                                     "No wallet for this merchant/currency");
        }
        const std::string walletId = fieldStr(walletRows[0]["id"]);
        const int64_t available = walletRows[0]["available_minor"].as<int64_t>();

        auto existing = co_await tx->execSqlCoro(
            std::string("SELECT ") + kPayoutCols +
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
            CreatePayoutResult replay;
            replay.payout = payoutToJson(existing[0]);
            replay.replayed = true;
            if (tx) tx->rollback();
            co_return replay;
        }

        co_await checkLimits(tx, merchantId, intendedId, "payout",
                             req.amount_minor);

        auto floatRow = co_await lockFloatAccount(tx, intendedId);
        if (floatRow && floatRow->balance < req.amount_minor) {
            if (tx) tx->rollback();
            throw ApiError::unavailable(
                "float_low",
                "Rail float for " + intendedId + " is below the payout amount");
        }
        if (available < req.amount_minor + fee) {
            if (tx) tx->rollback();
            throw ApiError::conflict("insufficient_funds",
                                     "Wallet balance is insufficient");
        }

        const std::optional<std::string> beneficiaryIdArg =
            dest.beneficiaryId.empty()
                ? std::optional<std::string>{}
                : std::optional<std::string>{dest.beneficiaryId};
        const std::optional<std::string> payoutBatchIdArg =
            req.payout_batch_id.empty()
                ? std::optional<std::string>{}
                : std::optional<std::string>{req.payout_batch_id};
        auto inserted = co_await tx->execSqlCoro(
            std::string("INSERT INTO \"transaction\" (merchant_id, wallet_id,"
                        " type, status, amount_minor, fee_minor, currency,"
                        " rail_id, idempotency_key, request_hash, customer_ref,"
                        " destination_type, destination_ref, destination_network,"
                        " destination_bank_code, beneficiary_name, beneficiary_id,"
                        " payout_batch_id)"
                        " VALUES ($1::uuid, $2::uuid, 'payout', 'pending', $3,"
                        " $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14,"
                        " $15::uuid, $16::uuid)"
                        " RETURNING ") +
                kPayoutCols,
            merchantId, walletId, req.amount_minor, fee, req.currency, intendedId,
            req.idempotency_key, requestHash, dest.ref, dest.type, dest.ref,
            dest.network, dest.bankCode, dest.name, beneficiaryIdArg,
            payoutBatchIdArg);
        const std::string txnId = fieldStr(inserted[0]["id"]);

        co_await tx->execSqlCoro(
            "UPDATE wallet SET available_minor = available_minor - $1,"
            " version = version + 1, updated_at = now() WHERE id = $2::uuid",
            req.amount_minor + fee, walletId);
        if (floatRow) {
            co_await tx->execSqlCoro(
                "UPDATE safeguarding_account SET balance_minor = balance_minor - $1,"
                " updated_at = now() WHERE id = $2::uuid",
                req.amount_minor, floatRow->id);
        }
        const int64_t balance_after = available - req.amount_minor - fee;
        const std::string base = "payout:" + txnId;
        const std::string reserveDebitKey = base + ":reserve-debit";
        const std::string reserveRailKey = base + ":reserve-rail";
        const std::string reserveFeeKey = base + ":reserve-fee";
        co_await tx->execSqlCoro(
            "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
            " transaction_id, direction, amount_minor, currency,"
            " balance_after_minor, reference, idempotency_key)"
            " VALUES ('customer_wallet', $1::uuid, $2::uuid, $3::uuid, 'debit',"
            " $4, $5, $6, $7, $8)",
            merchantId, walletId, txnId, req.amount_minor + fee, req.currency,
            balance_after, dest.ref, reserveDebitKey);
        co_await tx->execSqlCoro(
            "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
            " transaction_id, direction, amount_minor, currency,"
            " balance_after_minor, reference, idempotency_key)"
            " VALUES ('rail_float', $1::uuid, NULL, $2::uuid, 'credit', $3, $4,"
            " NULL, $5, $6)",
            merchantId, txnId, req.amount_minor, req.currency, dest.ref,
            reserveRailKey);
        if (fee > 0) {
            co_await tx->execSqlCoro(
                "INSERT INTO ledger_entry (account_code, merchant_id, wallet_id,"
                " transaction_id, direction, amount_minor, currency,"
                " balance_after_minor, reference, idempotency_key)"
                " VALUES ('fee_income', $1::uuid, NULL, $2::uuid, 'credit', $3,"
                " $4, NULL, $5, $6)",
                merchantId, txnId, fee, req.currency, dest.ref,
                reserveFeeKey);
        }
        db::CommitTransaction committer{std::move(tx)};
        if (!(co_await committer)) {
            throw ApiError::unavailable("payout_unavailable",
                                        "Payout could not be reserved");
        }
        CreatePayoutResult out;
        out.payout = payoutToJson(inserted[0]);
        co_return out;
    } catch (const ApiError&) {
        throw;
    } catch (const drogon::orm::DrogonDbException& e) {
        if (tx) tx->rollback();
        if (!isUniqueViolation(e)) {
            LOG_ERROR << "createPayout failed: " << e.base().what();
            throw ApiError::unavailable("payout_unavailable",
                                        "Payout service unavailable");
        }
        payoutReplayRace = true;  // no awaiting inside the handler
    }
    if (payoutReplayRace) {
        auto rows = co_await db->execSqlCoro(
            std::string("SELECT ") + kPayoutCols +
                ", request_hash FROM \"transaction\""
                " WHERE merchant_id = $1::uuid AND idempotency_key = $2",
            merchantId, req.idempotency_key);
        if (rows.empty() ||
            optStr(rows[0]["request_hash"]) != requestHash) {
            throw ApiError::conflict(
                "idempotency_conflict",
                "Idempotency key already used with a different payload");
        }
        CreatePayoutResult replay;
        replay.payout = payoutToJson(rows[0]);
        replay.replayed = true;
        co_return replay;
    }
}

drogon::Task<Json::Value> createBulkPayouts(const auth::IdentityCtx& ctx,
                                            BulkPayoutRequest req) {
    const std::string merchantId = resolveMerchant(ctx, req.merchant_id);
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required for platform operators");
    }
    if (!isUuidLike(merchantId)) {
        throw ApiError::notFound("merchant_not_found", "Merchant not found");
    }
    if (req.batch_key.empty()) {
        throw ApiError::badRequest("invalid_request", "batchKey is required");
    }
    if (req.items.empty() || req.items.size() > 500) {
        throw ApiError::badRequest("invalid_request",
                                   "items must contain 1..500 entries");
    }
    auto db = requireDb();
    auto batchRows = co_await db->execSqlCoro(
        "INSERT INTO payout_batch (merchant_id, total_count) VALUES ($1::uuid, $2)"
        " RETURNING id::text AS id",
        merchantId, static_cast<int>(req.items.size()));
    const std::string batchId = fieldStr(batchRows[0]["id"]);

    Json::Value items(Json::arrayValue);
    int accepted = 0;
    int rejected = 0;
    for (std::size_t i = 0; i < req.items.size(); ++i) {
        auto item = req.items[i];
        item.merchant_id = merchantId;
        if (item.currency.empty()) item.currency = req.currency;
        if (item.idempotency_key.empty()) {
            item.idempotency_key = req.batch_key + ":" + std::to_string(i);
        }
        item.payout_batch_id = batchId;
        Json::Value entry;
        entry["index"] = static_cast<int>(i);
        try {
            auto result = co_await createPayout(ctx, std::move(item));
            entry["transactionId"] = result.payout["id"];
            entry["status"] = result.payout["status"];
            entry["feeMinor"] = result.payout["feeMinor"];
            entry["replayed"] = result.replayed;
            ++accepted;
        } catch (const ApiError& e) {
            entry["status"] = "rejected";
            Json::Value err;
            err["code"] = e.code;
            err["message"] = e.message;
            entry["error"] = err;
            ++rejected;
        }
        items.append(entry);
    }
    Json::Value out;
    out["batchId"] = batchId;
    out["merchantId"] = merchantId;
    out["totalCount"] = static_cast<int>(req.items.size());
    out["acceptedCount"] = accepted;
    out["rejectedCount"] = rejected;
    out["items"] = items;
    co_return out;
}

drogon::Task<Json::Value> getPayout(const auth::IdentityCtx& ctx,
                                    const std::string& payout_id) {
    if (!isUuidLike(payout_id)) {
        throw ApiError::notFound("payout_not_found", "Payout not found");
    }
    auto db = requireDb();
    try {
        const std::string scope =
            ctx.isMerchant() ? ctx.merchantId : std::string{};
        auto rows = co_await db->execSqlCoro(
            std::string("SELECT ") + kPayoutCols +
                " FROM \"transaction\""
                " WHERE id = $1::uuid AND type = 'payout'"
                " AND ($2 = '' OR merchant_id = $2::uuid)",
            payout_id, scope);
        if (rows.empty()) {
            throw ApiError::notFound("payout_not_found", "Payout not found");
        }
        co_return payoutToJson(rows[0]);
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "getPayout failed: " << e.what();
        throw ApiError::unavailable("payout_unavailable",
                                    "Payout service unavailable");
    }
}

drogon::Task<Json::Value> listPayouts(const auth::IdentityCtx& ctx,
                                      const std::string& merchant_id_param,
                                      const std::string& status,
                                      const std::string& payout_batch_id,
                                      int limit, const std::string& cursor_ts,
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
            std::string("SELECT ") + kPayoutCols +
                " FROM \"transaction\""
                " WHERE type = 'payout'"
                " AND ($1 = '' OR merchant_id = $1::uuid)"
                " AND ($2 = '' OR status = $2)"
                " AND ($3 = '' OR payout_batch_id = $3::uuid)"
                " AND ($4 = '' OR (created_at, id) < ($4::timestamptz, $5::uuid))"
                " ORDER BY created_at DESC, id DESC LIMIT $6",
            merchantScope, status, payout_batch_id, cursorTsBind, cursorIdBind,
            static_cast<int64_t>(limit + 1));
        Json::Value items(Json::arrayValue);
        const bool hasMore = static_cast<int>(rows.size()) > limit;
        const int take = hasMore ? limit : static_cast<int>(rows.size());
        for (int i = 0; i < take; ++i) items.append(payoutToJson(rows[i]));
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
        LOG_ERROR << "listPayouts failed: " << e.what();
        throw ApiError::unavailable("payout_unavailable",
                                    "Payout service unavailable");
    }
}

drogon::Task<int64_t> processPendingPayouts(int limit) {
    if (limit < 1) limit = 1;
    if (limit > 500) limit = 500;
    auto db = requireDb();
    int64_t progressed = 0;

    // 1) Initiate pending payouts (atomic claim pending -> processing).
    auto pending = co_await db->execSqlCoro(
        std::string("SELECT ") + kPayoutCols +
            " FROM \"transaction\""
            " WHERE type = 'payout' AND status = 'pending'"
            " ORDER BY created_at ASC LIMIT $1",
        static_cast<int64_t>(limit));
    for (const auto& row : pending) {
        const std::string txnId = fieldStr(row["id"]);
        auto claimed = co_await db->execSqlCoro(
            std::string("UPDATE \"transaction\" SET status = 'processing',"
                        " payout_attempts = payout_attempts + 1,"
                        " updated_at = now()"
                        " WHERE id = $1::uuid AND status = 'pending' RETURNING ") +
                kPayoutCols,
            txnId);
        if (claimed.empty()) continue;  // another worker/webhook won
        const PayoutRow txn = payoutFromRow(claimed[0]);

        gateway::PayoutRequest greq;
        greq.merchant_id = txn.merchantId;
        greq.idempotency_key = fieldStr(claimed[0]["idempotency_key"]);
        greq.amount_minor = txn.amount;
        greq.currency = txn.currency;
        greq.destination_type = fieldStr(claimed[0]["destination_type"]);
        greq.destination_ref = fieldStr(claimed[0]["destination_ref"]);
        greq.beneficiary_name = fieldStr(claimed[0]["beneficiary_name"]);
        greq.network = optStr(claimed[0]["destination_network"]);
        greq.bank_code = optStr(claimed[0]["destination_bank_code"]);
        const gateway::GatewayCapability capability =
            greq.destination_type == "wallet"
                ? gateway::GatewayCapability::PayoutToWallet
                : gateway::GatewayCapability::PayoutToBank;

        gateway::PayoutResult gres;
        bool dispatchThrew = false;
        bool dispatchRetryable = false;
        bool dispatchUnknownError = false;
        std::string dispatchErrorCode;
        try {
            gres = co_await gateway::defaultRouter().executePayout(
                greq, capability, txn.railId);
        } catch (const gateway::GatewayError& e) {
            // Record only: handling awaits, which is ill-formed in handlers.
            dispatchThrew = true;
            dispatchRetryable = e.retryable();
            dispatchErrorCode = e.code();
        } catch (const std::exception& e) {
            LOG_ERROR << "processPendingPayouts dispatch failed for " << txnId
                      << ": " << e.what();
            dispatchThrew = true;
            dispatchUnknownError = true;
        }
        if (dispatchThrew) {
            if (dispatchRetryable && txn.payoutAttempts < 5) {
                co_await db->execSqlCoro(
                    "UPDATE \"transaction\" SET status = 'pending',"
                    " failure_code = $1, updated_at = now()"
                    " WHERE id = $2::uuid AND status = 'processing'",
                    dispatchErrorCode, txnId);
                continue;
            }
            if (dispatchUnknownError) {
                co_await db->execSqlCoro(
                    "UPDATE \"transaction\" SET status = 'pending', updated_at = now()"
                    " WHERE id = $1::uuid AND status = 'processing'",
                    txnId);
                continue;
            }
            auto tx = co_await db->newTransactionCoro();
            auto locked = co_await tx->execSqlCoro(
                std::string("SELECT ") + kPayoutCols +
                    " FROM \"transaction\" WHERE id = $1::uuid FOR UPDATE",
                txnId);
            if (!locked.empty() &&
                fieldStr(locked[0]["status"]) == "processing") {
                const PayoutRow claimedTxn = payoutFromRow(locked[0]);
                co_await reversePayoutEntries(tx, claimedTxn, "failed",
                                              dispatchErrorCode);
                db::CommitTransaction committer{std::move(tx)};
                if (co_await committer) ++progressed;
            } else {
                if (tx) tx->rollback();
            }
            continue;
        }

        // Record the rail outcome under the row lock (webhook may have won).
        auto tx = co_await db->newTransactionCoro();
        auto locked = co_await tx->execSqlCoro(
            std::string("SELECT ") + kPayoutCols +
                " FROM \"transaction\" WHERE id = $1::uuid FOR UPDATE",
            txnId);
        if (locked.empty() || fieldStr(locked[0]["status"]) != "processing") {
            if (tx) tx->rollback();
            continue;
        }
        PayoutRow lockedTxn = payoutFromRow(locked[0]);
        lockedTxn.railId = gres.gateway_id;
        lockedTxn.externalRef = gres.external_ref;
        if (gres.status == gateway::CanonicalStatus::Failed) {
            co_await tx->execSqlCoro(
                "UPDATE \"transaction\" SET rail_id = $1, external_ref = $2"
                " WHERE id = $3::uuid",
                gres.gateway_id, gres.external_ref, txnId);
            co_await reversePayoutEntries(tx, lockedTxn, "reversed",
                                          "provider_failed");
        } else {
            co_await tx->execSqlCoro(
                "UPDATE \"transaction\" SET rail_id = $1, external_ref = $2,"
                " updated_at = now() WHERE id = $3::uuid",
                gres.gateway_id, gres.external_ref, txnId);
            if (gres.status == gateway::CanonicalStatus::Success) {
                co_await finalizePayoutSuccess(tx, lockedTxn);
            }
        }
        db::CommitTransaction committer{std::move(tx)};
        if (co_await committer) ++progressed;
    }

    // 2) Poll processing payouts whose last touch was >= 60s ago.
    auto processing = co_await db->execSqlCoro(
        std::string("SELECT ") + kPayoutCols +
            " FROM \"transaction\""
            " WHERE type = 'payout' AND status = 'processing'"
            " AND rail_id IS NOT NULL AND external_ref IS NOT NULL"
            " AND updated_at < now() - interval '60 seconds'"
            " ORDER BY updated_at ASC LIMIT $1",
        static_cast<int64_t>(limit));
    for (const auto& row : processing) {
        const std::string txnId = fieldStr(row["id"]);
        const std::string railId = optStr(row["rail_id"]);
        const std::string externalRef = optStr(row["external_ref"]);
        gateway::StatusResult status;
        try {
            status = co_await gateway::defaultRouter().executeStatusCheck(
                railId, externalRef);
        } catch (const std::exception& e) {
            LOG_WARN << "processPendingPayouts poll failed for " << txnId
                     << ": " << e.what();
            continue;
        }
        auto tx = co_await db->newTransactionCoro();
        auto locked = co_await tx->execSqlCoro(
            std::string("SELECT ") + kPayoutCols +
                " FROM \"transaction\" WHERE id = $1::uuid FOR UPDATE",
            txnId);
        if (locked.empty() || fieldStr(locked[0]["status"]) != "processing") {
            if (tx) tx->rollback();
            continue;
        }
        const PayoutRow lockedTxn = payoutFromRow(locked[0]);
        if (status.status == gateway::CanonicalStatus::Success) {
            co_await finalizePayoutSuccess(tx, lockedTxn);
        } else if (status.status == gateway::CanonicalStatus::Failed) {
            co_await reversePayoutEntries(tx, lockedTxn, "reversed",
                                          "provider_failed");
        } else {
            co_await tx->execSqlCoro(
                "UPDATE \"transaction\" SET updated_at = now() WHERE id = $1::uuid",
                txnId);
        }
        db::CommitTransaction committer{std::move(tx)};
        if (co_await committer) ++progressed;
    }
    co_return progressed;
}

drogon::Task<WebhookApplyResult> applyPayoutWebhook(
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
            std::string("SELECT ") + kPayoutCols +
                " FROM \"transaction\""
                " WHERE type = 'payout' AND rail_id = $1"
                " AND (external_ref = $2 OR idempotency_key = $2)"
                " ORDER BY (external_ref = $2) DESC LIMIT 1 FOR UPDATE",
            gateway_id, parsed.external_ref);
        if (rows.empty()) {
            if (tx) tx->rollback();
            result.reason = "transaction_not_found";
            co_return result;
        }
        const PayoutRow txn = payoutFromRow(rows[0]);
        result.transaction_id = txn.id;
        result.status = txn.status;
        const bool active = txn.status == "pending" || txn.status == "processing";

        if (parsed.status_hint == gateway::CanonicalStatus::Success) {
            if (active) {
                co_await finalizePayoutSuccess(tx, txn);
                db::CommitTransaction committer{std::move(tx)};
                if (!(co_await committer)) {
                    throw ApiError::unavailable("webhook_unavailable",
                                                "Payout outcome could not be applied");
                }
                result.applied = true;
                result.status = "succeeded";
                result.reason = "finalized";
                co_return result;
            }
            if (tx) tx->rollback();
            result.duplicate = txn.status == "succeeded";
            result.reason = "terminal_state";
            co_return result;
        }

        if (parsed.status_hint == gateway::CanonicalStatus::Failed) {
            if (active) {
                const std::string final_status =
                    txn.externalRef.empty() ? "failed" : "reversed";
                co_await reversePayoutEntries(tx, txn, final_status,
                                              "provider_failed");
                db::CommitTransaction committer{std::move(tx)};
                if (!(co_await committer)) {
                    throw ApiError::unavailable("webhook_unavailable",
                                                "Payout outcome could not be applied");
                }
                result.applied = true;
                result.status = final_status;
                result.reason = "reversed";
                co_return result;
            }
            if (tx) tx->rollback();
            result.duplicate = txn.status == "succeeded" ||
                               txn.status == "failed" ||
                               txn.status == "reversed";
            result.reason = "terminal_state";
            co_return result;
        }

        if (tx) tx->rollback();
        result.reason = "no_action_for_hint";
        co_return result;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        if (tx) tx->rollback();
        LOG_ERROR << "applyPayoutWebhook failed: " << e.what();
        throw ApiError::unavailable("webhook_unavailable",
                                    "Webhook processing unavailable");
    }
}

drogon::Task<int64_t> checkRailFloatAlerts() {
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, bank_ref, balance_minor, threshold_minor"
        " FROM safeguarding_account"
        " WHERE account_type = 'rail_float' AND status = 'active'"
        " AND threshold_minor > 0 AND balance_minor < threshold_minor");
    const int64_t day = nowEpochSeconds() / 86400;
    int64_t alerted = 0;
    for (const auto& row : rows) {
        const std::string account_id = fieldStr(row["id"]);
        Json::Value payload;
        payload["bankRef"] = fieldStr(row["bank_ref"]);
        payload["balanceMinor"] = row["balance_minor"].as<int64_t>();
        payload["thresholdMinor"] = row["threshold_minor"].as<int64_t>();
        const std::string bankRef = fieldStr(row["bank_ref"]);
        const std::string dedupeKey =
            "rail_float_low:" + account_id + ":" + std::to_string(day);
        const std::string payloadText = payload.toStyledString();
        auto inserted = co_await db->execSqlCoro(
            "INSERT INTO outbox_event (merchant_id, aggregate_type,"
            " aggregate_id, event_type, external_ref, dedupe_key, payload)"
            " VALUES (NULL, 'safeguarding_account', $1::uuid, 'rail_float_low',"
            " $2, $3, $4::jsonb) ON CONFLICT (dedupe_key) DO NOTHING",
            account_id, bankRef, dedupeKey, payloadText);
        if (inserted.affectedRows() == 1) {
            ++alerted;
            LOG_WARN << "Rail float low: " << fieldStr(row["bank_ref"])
                     << " balance=" << row["balance_minor"].as<int64_t>()
                     << " threshold=" << row["threshold_minor"].as<int64_t>();
        }
    }
    co_return alerted;
}

}  // namespace magmapay::payments
