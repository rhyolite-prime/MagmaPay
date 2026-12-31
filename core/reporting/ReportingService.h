#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>
#include <vector>

namespace magmapay::reporting {

// FR-12 reporting reads (Phase 6): cash flow by rail (12.1), fee/commission
// (12.3), settlement by cycle (12.4), visitor volume by merchant (12.6
// subset). Transaction statements (12.2) live in portal::StatementService;
// reconciliation report (12.5) in recon::buildReport. All reports render to
// CSV here or in their owning service (12.8; PDF/Excel deferred). Scheduled
// delivery (12.7) is deferred — reports are generated on demand.

struct ReportWindow {
    std::string from;  // YYYY-MM-DD inclusive
    std::string to;    // YYYY-MM-DD inclusive
};

struct CashFlowRow {
    std::string railId;  // "(internal)" for null rail
    std::string currency;
    int64_t inflowCount = 0;
    int64_t inflowGrossMinor = 0;
    int64_t inflowFeeMinor = 0;
    int64_t payoutCount = 0;
    int64_t payoutGrossMinor = 0;
    int64_t payoutFeeMinor = 0;
};

// Merchant callers are scoped to their own rows; platform callers may pass
// merchantIdOverride (empty = all merchants).
drogon::Task<std::vector<CashFlowRow>> cashFlow(
    const auth::IdentityCtx& ctx, const std::string& merchantIdOverride,
    const std::string& gatewayId, ReportWindow window);

struct FeeRow {
    std::string day;
    std::string railId;
    int64_t inflowFeeMinor = 0;
    int64_t payoutFeeMinor = 0;
    int64_t totalFeeMinor = 0;
};

// Platform-only (revenue). Controller enforces.
drogon::Task<std::vector<FeeRow>> feeReport(ReportWindow window,
                                            const std::string& gatewayId);

struct SettlementReportRow {
    std::string gatewayId;  // "(all rails)" for null-policy batches
    std::string currency;
    int64_t batches = 0;
    int64_t grossMinor = 0;
    int64_t feeMinor = 0;
    int64_t netMinor = 0;
    int64_t txnCount = 0;
};

drogon::Task<std::vector<SettlementReportRow>> settlementReport(
    const auth::IdentityCtx& ctx, const std::string& merchantIdOverride,
    ReportWindow window);

struct VolumeRow {
    std::string merchantId;
    std::string merchantCode;
    int64_t inflowCount = 0;
    int64_t inflowGrossMinor = 0;
    int64_t payoutCount = 0;
    int64_t payoutGrossMinor = 0;
};

// Platform-only. Controller enforces.
drogon::Task<std::vector<VolumeRow>> volumeReport(ReportWindow window);

std::string cashFlowToCsv(const std::vector<CashFlowRow>& rows,
                          const ReportWindow& window);
std::string feeReportToCsv(const std::vector<FeeRow>& rows,
                           const ReportWindow& window);
std::string settlementReportToCsv(const std::vector<SettlementReportRow>& rows,
                                  const ReportWindow& window);
std::string volumeReportToCsv(const std::vector<VolumeRow>& rows,
                              const ReportWindow& window);

}  // namespace magmapay::reporting
