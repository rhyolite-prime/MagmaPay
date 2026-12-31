#include "LedgerService.h"
#include "../auth/Crypto.h"
#include "../db/TransactionUtil.h"
#include "../payments/PaymentService.h"
#include "../compliance/KycPolicy.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <map>

namespace magmapay::ledger {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

Json::Value optStr(const drogon::orm::Field& f) {
    if (f.isNull()) return Json::nullValue;
    return Json::Value(f.as<std::string>());
}

bool isUniqueViolation(const drogon::orm::DrogonDbException& e) {
    const std::string msg = e.base().what();
    return msg.find("duplicate key") != std::string::npos ||
           msg.find("unique") != std::string::npos;
}

std::string effectiveMerchantId(const auth::IdentityCtx& ctx,
                                const std::string& overrideId) {
    if (ctx.isMerchant()) {
        if (!overrideId.empty() && overrideId != ctx.merchantId) {
            throw ApiError::forbidden("forbidden",
                                      "Merchants can only access their own data");
        }
        return ctx.merchantId;
    }
    if (overrideId.empty()) {
        throw ApiError::badRequest("merchant_id_required",
                                   "merchant_id query parameter is required");
    }
    return overrideId;
}

struct WalletRow {
    std::string id;
    std::string merchantId;
    std::string currency;
    int64_t available = 0;
    int64_t pending = 0;
};

// Locks the two wallets in id order (deadlock avoidance) inside `tx`.
drogon::Task<std::map<std::string, WalletRow>> lockWallets(
    const drogon::orm::DbClientPtr& tx, const std::string& a,
    const std::string& b) {
    auto rows = co_await tx->execSqlCoro(
        "SELECT id::text AS id, merchant_id::text AS merchant_id, currency,"
        " available_minor, pending_minor FROM wallet"
        " WHERE id IN ($1::uuid, $2::uuid) ORDER BY id FOR UPDATE",
        a, b);
    std::map<std::string, WalletRow> out;
    for (const auto& row : rows) {
        WalletRow w;
        w.id = fieldStr(row["id"]);
        w.merchantId = fieldStr(row["merchant_id"]);
        w.currency = fieldStr(row["currency"]);
        w.available = row["available_minor"].as<int64_t>();
        w.pending = row["pending_minor"].as<int64_t>();
        out[w.id] = w;
    }
    co_return out;
}

drogon::Task<void> requireMerchantsActive(const drogon::orm::DbClientPtr& tx,
                                          const std::string& m1,
                                          const std::string& m2) {
    auto rows = co_await tx->execSqlCoro(
        "SELECT id::text AS id, status, kyc_status FROM merchant"
        " WHERE id IN ($1::uuid, $2::uuid)",
        m1, m2);
    if (rows.size() < 2) {
        throw ApiError::conflict("merchant_not_found", "Wallet merchant not found");
    }
    for (const auto& row : rows) {
        if (fieldStr(row["status"]) != "active") {
            throw ApiError::conflict("merchant_not_active",
                                     "Both merchants must be active");
        }
        // FR-16.1: KYC rejected/suspended merchants cannot move value.
        if (compliance::kycBlocksTransactions(fieldStr(row["kyc_status"]))) {
            throw ApiError::forbidden(
                "kyc_not_approved",
                "Merchant KYC is " + fieldStr(row["kyc_status"]) +
                    "; transfers are blocked");
        }
    }
}

Json::Value transactionToJson(const drogon::orm::Result& rows, std::size_t i) {
    const auto& row = rows[i];
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["walletId"] = fieldStr(row["wallet_id"]);
    j["type"] = fieldStr(row["type"]);
    j["status"] = fieldStr(row["status"]);
    j["amountMinor"] = row["amount_minor"].as<int64_t>();
    j["feeMinor"] = row["fee_minor"].as<int64_t>();
    j["currency"] = fieldStr(row["currency"]);
    j["railId"] = optStr(row["rail_id"]);
    j["externalRef"] = optStr(row["external_ref"]);
    j["idempotencyKey"] = fieldStr(row["idempotency_key"]);
    j["counterpartyMerchantId"] = optStr(row["counterparty_merchant_id"]);
    j["fromWalletId"] = optStr(row["from_wallet_id"]);
    j["toWalletId"] = optStr(row["to_wallet_id"]);
    j["reversesTransactionId"] = optStr(row["reverses_transaction_id"]);
    j["settlementDueAt"] = optStr(row["settlement_due_at"]);
    j["availableAt"] = optStr(row["available_at"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    return j;
}

constexpr const char* kTransactionSelectCols =
    "id::text AS id, merchant_id::text AS merchant_id, wallet_id::text AS wallet_id,"
    " type, status, amount_minor, fee_minor, currency, rail_id, external_ref,"
    " idempotency_key, counterparty_merchant_id::text AS counterparty_merchant_id,"
    " from_wallet_id::text AS from_wallet_id, to_wallet_id::text AS to_wallet_id,"
    " reverses_transaction_id::text AS reverses_transaction_id,"
    " settlement_due_at::text AS settlement_due_at, available_at::text AS available_at,"
    " created_at::text AS created_at, updated_at::text AS updated_at";

}  // namespace

drogon::Task<TransferResult> transferInternal(const auth::IdentityCtx& ctx,
                                              TransferRequest req) {
    if (req.idempotencyKey.empty() || req.fromWalletId.empty() ||
        req.toWalletId.empty()) {
        throw ApiError::badRequest(
            "invalid_request",
            "idempotencyKey, fromWalletId and toWalletId are required");
    }
    if (req.fromWalletId == req.toWalletId) {
        throw ApiError::badRequest("invalid_request",
                                   "Source and destination wallets must differ");
    }
    if (req.amountMinor <= 0) {
        throw ApiError::badRequest("invalid_amount",
                                   "amountMinor must be greater than zero");
    }
    const int64_t feeMinor = payments::computeFeeMinor(req.amountMinor, req.feeBps);
    const std::string requestHash = crypto::sha256Hex(
        "transfer|" + req.fromWalletId + "|" + req.toWalletId + "|" +
        std::to_string(req.amountMinor) + "|" + req.currency + "|" +
        req.reference + "|" + std::to_string(req.feeBps));
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
    auto tx = co_await db->newTransactionCoro();
    try {
        auto wallets = co_await lockWallets(tx, req.fromWalletId, req.toWalletId);
        if (wallets.size() < 2) {
            if (tx) tx->rollback();
            throw ApiError::notFound("wallet_not_found", "Wallet not found");
        }
        const WalletRow& from = wallets[req.fromWalletId];
        const WalletRow& to = wallets[req.toWalletId];
        if (ctx.isMerchant() && from.merchantId != ctx.merchantId) {
            if (tx) tx->rollback();
            throw ApiError::forbidden("forbidden",
                                      "Source wallet does not belong to your merchant");
        }
        const std::string currency =
            req.currency.empty() ? from.currency : req.currency;
        if (currency != from.currency || currency != to.currency) {
            if (tx) tx->rollback();
            throw ApiError::badRequest("currency_mismatch",
                                       "Wallet currencies do not match the request");
        }
        // Idempotency: same key + same payload -> original result (no-op).
        auto existing = co_await tx->execSqlCoro(
            "SELECT id::text AS id, COALESCE(request_hash,'') AS request_hash"
            " FROM \"transaction\" WHERE merchant_id = $1::uuid AND idempotency_key = $2",
            from.merchantId, req.idempotencyKey);
        if (!existing.empty()) {
            if (fieldStr(existing[0]["request_hash"]) != requestHash) {
                if (tx) tx->rollback();
                throw ApiError::conflict(
                    "idempotency_conflict",
                    "Idempotency key was already used with a different payload");
            }
            TransferResult replay;
            replay.transactionId = fieldStr(existing[0]["id"]);
            replay.replayed = true;
            replay.fromAvailableAfter = from.available;
            replay.toAvailableAfter = to.available;
            if (tx) tx->rollback();
            co_return replay;
        }
        co_await requireMerchantsActive(tx, from.merchantId, to.merchantId);
        if (from.available < req.amountMinor + feeMinor) {
            if (tx) tx->rollback();
            throw ApiError::conflict("insufficient_funds",
                                     "Source wallet balance is insufficient");
        }
        auto inserted = co_await tx->execSqlCoro(
            "INSERT INTO \"transaction\" (merchant_id, wallet_id, type, status,"
            " amount_minor, fee_minor, currency, from_wallet_id, to_wallet_id,"
            " idempotency_key, request_hash, counterparty_merchant_id, available_at)"
            " VALUES ($1::uuid, $2::uuid, 'transfer', 'succeeded', $3, $4, $5,"
            " $2::uuid, $6::uuid, $7, $8, $9::uuid, now()) RETURNING id::text",
            from.merchantId, from.id, req.amountMinor, feeMinor, currency, to.id,
            req.idempotencyKey, requestHash, to.merchantId);
        const std::string txnId = fieldStr(inserted[0]["id"]);
        co_await tx->execSqlCoro(
            "UPDATE wallet SET available_minor = available_minor - $1,"
            " version = version + 1 WHERE id = $2::uuid",
            req.amountMinor + feeMinor, from.id);
        co_await tx->execSqlCoro(
            "UPDATE wallet SET available_minor = available_minor + $1,"
            " version = version + 1 WHERE id = $2::uuid",
            req.amountMinor, to.id);
        const int64_t fromAfter = from.available - req.amountMinor - feeMinor;
        const int64_t toAfter = to.available + req.amountMinor;
        co_await tx->execSqlCoro(
            "INSERT INTO ledger_entry (wallet_id, merchant_id, transaction_id,"
            " account_code, direction, amount_minor, currency, balance_after_minor,"
            " reference, idempotency_key)"
            " VALUES ($1::uuid, $2::uuid, $3::uuid, 'customer_wallet', 'debit',"
            " $4, $5, $6, $7, $8)",
            from.id, from.merchantId, txnId, req.amountMinor + feeMinor, currency,
            fromAfter, req.reference, req.idempotencyKey);
        const std::string feeKey = req.idempotencyKey + ":fee";
        if (feeMinor > 0) {
            co_await tx->execSqlCoro(
                "INSERT INTO ledger_entry (wallet_id, merchant_id, transaction_id,"
                " account_code, direction, amount_minor, currency,"
                " balance_after_minor, reference, idempotency_key)"
                " VALUES (NULL, $1::uuid, $2::uuid, 'fee_income', 'credit', $3,"
                " $4, NULL, $5, $6)",
                from.merchantId, txnId, feeMinor, currency, req.reference,
                feeKey);
        }
        // Outbox events for both parties (FR-6.3; drained in Phase 7).
        {
            Json::Value payload;
            payload["transactionId"] = txnId;
            payload["fromMerchantId"] = from.merchantId;
            payload["toMerchantId"] = to.merchantId;
            payload["amountMinor"] = req.amountMinor;
            payload["feeMinor"] = feeMinor;
            payload["currency"] = currency;
            const std::string payload_text = payload.toStyledString();
            const std::string completedKey = "transfer.completed:" + txnId;
            const std::string receivedKey = "transfer.received:" + txnId;
            co_await tx->execSqlCoro(
                "INSERT INTO outbox_event (merchant_id, aggregate_id,"
                " event_type, dedupe_key, payload)"
                " VALUES ($1::uuid, $2::uuid, 'transfer.completed', $3, $4::jsonb)"
                " ON CONFLICT (dedupe_key) DO NOTHING",
                from.merchantId, txnId, completedKey, payload_text);
            co_await tx->execSqlCoro(
                "INSERT INTO outbox_event (merchant_id, aggregate_id,"
                " event_type, dedupe_key, payload)"
                " VALUES ($1::uuid, $2::uuid, 'transfer.received', $3, $4::jsonb)"
                " ON CONFLICT (dedupe_key) DO NOTHING",
                to.merchantId, txnId, receivedKey, payload_text);
        }
        co_await tx->execSqlCoro(
            "INSERT INTO ledger_entry (wallet_id, merchant_id, transaction_id,"
            " account_code, direction, amount_minor, currency, balance_after_minor,"
            " reference, idempotency_key)"
            " VALUES ($1::uuid, $2::uuid, $3::uuid, 'customer_wallet', 'credit',"
            " $4, $5, $6, $7, $8)",
            to.id, to.merchantId, txnId, req.amountMinor, currency, toAfter,
            req.reference, req.idempotencyKey);
        db::CommitTransaction committer{std::move(tx)};
        if (!(co_await committer)) {
            throw ApiError::unavailable("ledger_unavailable",
                                        "Ledger transaction could not commit");
        }
        TransferResult out;
        out.transactionId = txnId;
        out.fromAvailableAfter = fromAfter;
        out.toAvailableAfter = toAfter;
        co_return out;
    } catch (const ApiError&) {
        throw;
    } catch (const drogon::orm::DrogonDbException& e) {
        if (tx) tx->rollback();
        if (isUniqueViolation(e)) {
            throw ApiError::conflict(
                "idempotency_conflict",
                "Idempotency key was already used with a different payload");
        }
        LOG_ERROR << "transferInternal failed: " << e.base().what();
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
}

drogon::Task<TransferResult> reverseTransaction(const auth::IdentityCtx& ctx,
                                                ReversalRequest req) {
    if (req.idempotencyKey.empty() || req.transactionId.empty()) {
        throw ApiError::badRequest("invalid_request",
                                   "idempotencyKey and transactionId are required");
    }
    const std::string requestHash = crypto::sha256Hex(
        "reversal|" + req.transactionId + "|" + req.reason);
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
    auto tx = co_await db->newTransactionCoro();
    try {
        auto origRows = co_await tx->execSqlCoro(
            "SELECT id::text AS id, merchant_id::text AS merchant_id, type, status,"
            " amount_minor, currency, from_wallet_id::text AS from_wallet_id,"
            " to_wallet_id::text AS to_wallet_id,"
            " counterparty_merchant_id::text AS counterparty_merchant_id"
            " FROM \"transaction\" WHERE id = $1::uuid FOR UPDATE",
            req.transactionId);
        if (origRows.empty()) {
            if (tx) tx->rollback();
            throw ApiError::notFound("transaction_not_found",
                                     "Transaction not found");
        }
        const auto& orig = origRows[0];
        const std::string origMerchant = fieldStr(orig["merchant_id"]);
        if (ctx.isMerchant() && origMerchant != ctx.merchantId) {
            if (tx) tx->rollback();
            throw ApiError::notFound("transaction_not_found",
                                     "Transaction not found");
        }
        const std::string origFrom = fieldStr(orig["from_wallet_id"]);
        const std::string origTo = fieldStr(orig["to_wallet_id"]);
        const std::string origType = fieldStr(orig["type"]);
        const std::string origStatus = fieldStr(orig["status"]);
        const int64_t amount = orig["amount_minor"].as<int64_t>();
        const std::string currency = fieldStr(orig["currency"]);
        if (origType != "transfer" || origFrom.empty() || origTo.empty()) {
            if (tx) tx->rollback();
            throw ApiError::badRequest(
                "unsupported_reversal",
                "Only internal transfers can be reversed in Phase 1");
        }
        auto wallets = co_await lockWallets(tx, origFrom, origTo);
        if (wallets.size() < 2) {
            if (tx) tx->rollback();
            throw ApiError::notFound("wallet_not_found", "Wallet not found");
        }
        const WalletRow& origFromW = wallets[origFrom];
        const WalletRow& origToW = wallets[origTo];
        // Idempotent replay of the same reversal request.
        auto existing = co_await tx->execSqlCoro(
            "SELECT id::text AS id, COALESCE(request_hash,'') AS request_hash"
            " FROM \"transaction\" WHERE merchant_id = $1::uuid AND idempotency_key = $2"
            " AND type = 'reversal'",
            origMerchant, req.idempotencyKey);
        if (!existing.empty()) {
            if (fieldStr(existing[0]["request_hash"]) != requestHash) {
                if (tx) tx->rollback();
                throw ApiError::conflict(
                    "idempotency_conflict",
                    "Idempotency key was already used with a different payload");
            }
            TransferResult replay;
            replay.transactionId = fieldStr(existing[0]["id"]);
            replay.replayed = true;
            replay.fromAvailableAfter = origFromW.available;
            replay.toAvailableAfter = origToW.available;
            if (tx) tx->rollback();
            co_return replay;
        }
        if (origStatus != "succeeded") {
            if (tx) tx->rollback();
            throw ApiError::conflict("not_reversible",
                                     "Only a succeeded transfer can be reversed");
        }
        co_await requireMerchantsActive(tx, origFromW.merchantId,
                                        origToW.merchantId);
        if (origToW.available < amount) {
            if (tx) tx->rollback();
            throw ApiError::conflict(
                "insufficient_to_reverse",
                "Receiving wallet no longer holds enough to reverse");
        }
        auto inserted = co_await tx->execSqlCoro(
            "INSERT INTO \"transaction\" (merchant_id, wallet_id, type, status,"
            " amount_minor, fee_minor, currency, from_wallet_id, to_wallet_id,"
            " idempotency_key, request_hash, counterparty_merchant_id,"
            " reverses_transaction_id, available_at)"
            " VALUES ($1::uuid, $2::uuid, 'reversal', 'succeeded', $3, 0, $4,"
            " $5::uuid, $6::uuid, $7, $8,"
            " CASE WHEN $9 = '' THEN NULL ELSE $9::uuid END, $10::uuid, now())"
            " RETURNING id::text",
            origMerchant, origTo, amount, currency, origTo, origFrom,
            req.idempotencyKey, requestHash,
            fieldStr(orig["counterparty_merchant_id"]), req.transactionId);
        const std::string reversalId = fieldStr(inserted[0]["id"]);
        co_await tx->execSqlCoro(
            "UPDATE wallet SET available_minor = available_minor - $1,"
            " version = version + 1 WHERE id = $2::uuid",
            amount, origTo);
        co_await tx->execSqlCoro(
            "UPDATE wallet SET available_minor = available_minor + $1,"
            " version = version + 1 WHERE id = $2::uuid",
            amount, origFrom);
        const int64_t toAfter = origToW.available - amount;
        const int64_t fromAfter = origFromW.available + amount;
        co_await tx->execSqlCoro(
            "INSERT INTO ledger_entry (wallet_id, merchant_id, transaction_id,"
            " account_code, direction, amount_minor, currency, balance_after_minor,"
            " reference, idempotency_key)"
            " VALUES ($1::uuid, $2::uuid, $3::uuid, 'customer_wallet', 'debit',"
            " $4, $5, $6, $7, $8)",
            origTo, origToW.merchantId, reversalId, amount, currency, toAfter,
            req.reason, req.idempotencyKey);
        co_await tx->execSqlCoro(
            "INSERT INTO ledger_entry (wallet_id, merchant_id, transaction_id,"
            " account_code, direction, amount_minor, currency, balance_after_minor,"
            " reference, idempotency_key)"
            " VALUES ($1::uuid, $2::uuid, $3::uuid, 'customer_wallet', 'credit',"
            " $4, $5, $6, $7, $8)",
            origFrom, origFromW.merchantId, reversalId, amount, currency, fromAfter,
            req.reason, req.idempotencyKey);
        co_await tx->execSqlCoro(
            "UPDATE \"transaction\" SET status = 'reversed' WHERE id = $1::uuid",
            req.transactionId);
        db::CommitTransaction committer{std::move(tx)};
        if (!(co_await committer)) {
            throw ApiError::unavailable("ledger_unavailable",
                                        "Ledger transaction could not commit");
        }
        TransferResult out;
        out.transactionId = reversalId;
        out.fromAvailableAfter = toAfter;
        out.toAvailableAfter = fromAfter;
        co_return out;
    } catch (const ApiError&) {
        throw;
    } catch (const drogon::orm::DrogonDbException& e) {
        if (tx) tx->rollback();
        if (isUniqueViolation(e)) {
            throw ApiError::conflict(
                "idempotency_conflict",
                "Idempotency key was already used with a different payload");
        }
        LOG_ERROR << "reverseTransaction failed: " << e.base().what();
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
}

drogon::Task<Json::Value> walletBalances(const auth::IdentityCtx& ctx,
                                         const std::string& merchantIdOverride) {
    const std::string merchantId = effectiveMerchantId(ctx, merchantIdOverride);
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
    try {
        auto rows = co_await db->execSqlCoro(
            "SELECT id::text AS id, currency, available_minor, pending_minor,"
            " version, updated_at::text AS updated_at FROM wallet"
            " WHERE merchant_id = $1::uuid ORDER BY currency",
            merchantId);
        Json::Value out(Json::arrayValue);
        for (const auto& row : rows) {
            Json::Value w;
            w["walletId"] = fieldStr(row["id"]);
            w["merchantId"] = merchantId;
            w["currency"] = fieldStr(row["currency"]);
            w["availableMinor"] = row["available_minor"].as<int64_t>();
            w["pendingMinor"] = row["pending_minor"].as<int64_t>();
            w["version"] = row["version"].as<int64_t>();
            w["updatedAt"] = fieldStr(row["updated_at"]);
            out.append(w);
        }
        co_return out;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "walletBalances failed: " << e.what();
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
}

drogon::Task<Json::Value> listTransactions(const auth::IdentityCtx& ctx,
                                           const std::string& merchantIdOverride,
                                           const std::string& status,
                                           const std::string& type, int limit,
                                           const std::string& cursorTs,
                                           const std::string& cursorId) {
    const std::string merchantId = effectiveMerchantId(ctx, merchantIdOverride);
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
    try {
        const std::string sql =
            std::string("SELECT ") + kTransactionSelectCols +
            " FROM \"transaction\""
            " WHERE (merchant_id = $1::uuid OR counterparty_merchant_id = $1::uuid)"
            " AND ($2 = '' OR status = $2)"
            " AND ($3 = '' OR type = $3)"
            " AND ($4 = '' OR (created_at, id) < ($4::timestamptz, $5::uuid))"
            " ORDER BY created_at DESC, id DESC LIMIT $6";
        // Empty cursor: PG infers $n::uuid/$n::timestamptz param types
        // at bind time and rejects '' before the $n = '' guard can
        // short-circuit. Infinity/max-uuid sentinels make the tuple
        // predicate always-true, i.e. first page.
        const std::string cursorTsBind =
            cursorTs.empty() ? std::string("infinity") : cursorTs;
        const std::string cursorIdBind =
            cursorId.empty() ? std::string("ffffffff-ffff-ffff-ffff-ffffffffffff") : cursorId;
        auto rows = co_await db->execSqlCoro(
            sql, merchantId, status, type, cursorTsBind, cursorIdBind,
            static_cast<int64_t>(limit + 1));
        Json::Value items(Json::arrayValue);
        const bool hasMore = static_cast<int>(rows.size()) > limit;
        const int take = hasMore ? limit : static_cast<int>(rows.size());
        for (int i = 0; i < take; ++i) items.append(transactionToJson(rows, i));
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
        LOG_ERROR << "listTransactions failed: " << e.what();
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
}

drogon::Task<Json::Value> getTransaction(const auth::IdentityCtx& ctx,
                                         const std::string& transactionId) {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
    try {
        const std::string sql = std::string("SELECT ") + kTransactionSelectCols +
                                " FROM \"transaction\" WHERE id = $1::uuid";
        auto rows = co_await db->execSqlCoro(sql, transactionId);
        if (rows.empty()) {
            throw ApiError::notFound("transaction_not_found",
                                     "Transaction not found");
        }
        if (ctx.isMerchant() && fieldStr(rows[0]["merchant_id"]) != ctx.merchantId &&
            fieldStr(rows[0]["counterparty_merchant_id"]) != ctx.merchantId) {
            throw ApiError::notFound("transaction_not_found",
                                     "Transaction not found");
        }
        co_return transactionToJson(rows, 0);
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "getTransaction failed: " << e.what();
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
}

}  // namespace magmapay::ledger
