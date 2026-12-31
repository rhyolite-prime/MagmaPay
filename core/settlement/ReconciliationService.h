#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>
#include <vector>

namespace magmapay::recon {

// Provider statement ingestion + auto-matching + break workflow
// (Phase 6, FR-7.1/7.2/7.3/7.5).
//
// Ingestion stores rail_statement + lines (deduplicated per rail reference),
// then immediately runs matching: lines whose external_ref + amount agree
// with an internal transaction are "matched"; amount disagreements become
// amount_mismatch breaks; rail-only lines become unmatched_rail_line
// breaks; succeeded internal collections in the statement window with no
// rail line become missing_in_statement breaks. 'topup' lines credit the
// rail float account (FR-7.6) exactly once via ledger idempotency keys.
// Re-running a match is safe: matched lines are skipped and breaks are
// unique per line / missing transaction.

struct StatementLineInput {
    std::string externalRef;
    std::string kind = "collection";  // collection|payout|topup|fee|other
    int64_t amountMinor = 0;
    std::string currency = "GHS";
    std::string occurredAt;  // ISO timestamp, empty = period end
};

struct IngestInput {
    std::string gatewayId;
    std::string periodStart;  // ISO timestamp
    std::string periodEnd;    // ISO timestamp
    std::string source = "api";  // api|file|mock
    std::vector<StatementLineInput> lines;
};

// Pure classification used by the matcher (unit-tested).
enum class LineClass { kMatched, kMismatched, kUnmatched, kSkipped };
LineClass classifyLine(bool txnFound, int64_t internalMinor,
                       const std::string& internalCurrency,
                       int64_t railMinor, const std::string& railCurrency);

drogon::Task<Json::Value> ingestStatement(const auth::IdentityCtx& ctx,
                                          IngestInput input,
                                          const std::string& ipAddress);

// Matches one statement (or all 'ingested' statements when id is empty).
drogon::Task<Json::Value> matchStatement(const auth::IdentityCtx& ctx,
                                         const std::string& statementId,
                                         const std::string& ipAddress);

drogon::Task<Json::Value> listStatements(const std::string& gatewayId,
                                         int limit,
                                         const std::string& cursorTs,
                                         const std::string& cursorId);

drogon::Task<Json::Value> listBreaks(const auth::IdentityCtx& ctx,
                                     const std::string& gatewayId,
                                     const std::string& status,
                                     const std::string& merchantIdOverride,
                                     int limit,
                                     const std::string& cursorTs,
                                     const std::string& cursorId);

drogon::Task<Json::Value> resolveBreak(const auth::IdentityCtx& ctx,
                                       const std::string& breakId,
                                       const std::string& status,
                                       const std::string& resolutionNote,
                                       const std::string& ipAddress);

// Per-gateway/period reconciliation report (FR-7.3). CSV via
// reconciliationReportToCsv when format=csv at the controller layer.
struct ReconReport {
    std::string gatewayId;
    std::string from;
    std::string to;
    int64_t internalCount = 0;
    int64_t internalGrossMinor = 0;
    int64_t internalFeeMinor = 0;
    int64_t railLineCount = 0;
    int64_t railGrossMinor = 0;
    int64_t matchedCount = 0;
    int64_t matchedGrossMinor = 0;
    int64_t mismatchedCount = 0;
    int64_t unmatchedCount = 0;
    int64_t missingCount = 0;
    int64_t openBreaks = 0;
    int64_t resolvedBreaks = 0;
};

drogon::Task<ReconReport> buildReport(const std::string& gatewayId,
                                      const std::string& from,
                                      const std::string& to);

std::string reconciliationReportToCsv(const ReconReport& report);

}  // namespace magmapay::recon
