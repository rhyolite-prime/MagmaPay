#pragma once

#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <cstdint>
#include <string>
#include "../auth/Identity.h"

namespace magmapay::ledger {

struct TransferRequest {
    std::string idempotencyKey;
    std::string fromWalletId;   // uuid text
    std::string toWalletId;     // uuid text
    int64_t amountMinor = 0;    // pesewas
    std::string currency;       // empty = wallet currency
    std::string reference;
    int feeBps = 0;             // optional platform fee (FR-6.2), basis points
};

struct TransferResult {
    std::string transactionId;
    bool replayed = false;
    int64_t fromAvailableAfter = 0;
    int64_t toAvailableAfter = 0;
};

struct ReversalRequest {
    std::string idempotencyKey;
    std::string transactionId;  // uuid text of the original transaction
    std::string reason;
};

// Internal wallet-to-wallet transfer (incl. cross-merchant B2B). Posts an
// immutable double-entry journal in one DB transaction: wallet rows are
// locked (id order), balances updated, debit/credit entries appended.
// Idempotent on (merchant_id, idempotency_key): an exact replay returns the
// original result; the same key with a different payload is a 409.
// Throws ApiError (400/403/404/409/503).
drogon::Task<TransferResult> transferInternal(const auth::IdentityCtx& ctx,
                                              TransferRequest req);

// Reverses a succeeded internal transfer with a compensating journal and
// marks the original 'reversed'. Idempotent like transferInternal.
drogon::Task<TransferResult> reverseTransaction(const auth::IdentityCtx& ctx,
                                                ReversalRequest req);

// Tenant-scoped reads. Merchant realm is forced to its own merchant_id
// (an override naming another merchant is 403); platform realm must pass
// merchantIdOverride. Returns JSON values ready for the envelope.
drogon::Task<Json::Value> walletBalances(const auth::IdentityCtx& ctx,
                                         const std::string& merchantIdOverride);
drogon::Task<Json::Value> listTransactions(const auth::IdentityCtx& ctx,
                                           const std::string& merchantIdOverride,
                                           const std::string& status,
                                           const std::string& type, int limit,
                                           const std::string& cursorTs,
                                           const std::string& cursorId);
drogon::Task<Json::Value> getTransaction(const auth::IdentityCtx& ctx,
                                         const std::string& transactionId);

}  // namespace magmapay::ledger
