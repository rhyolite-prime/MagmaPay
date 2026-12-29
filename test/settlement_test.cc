#include "../core/payments/PaymentService.h"
#include "../core/reporting/ReportingService.h"
#include "../core/settlement/ReconciliationService.h"
#include <drogon/drogon_test.h>

using namespace magmapay;

namespace {

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

// 2027-01-01 00:00 UTC is a Friday (epoch 1798761600).
constexpr int64_t kFri0000 = 1798761600LL;
constexpr int64_t kHour = 3600;
constexpr int64_t kDay = 86400;

}  // namespace

DROGON_TEST(SettlementBusinessDaySkipsWeekend) {
    payments::SettlementPolicy policy;
    policy.schedule_type = "daily_cutoff";
    policy.cutoff_time = "16:00";
    policy.business_day_calendar = "GH";

    // Friday 10:00 -> today 16:00 (business day, unchanged).
    CHECK(payments::nextSettlementDueEpoch(policy, kFri0000 + 10 * kHour) ==
          kFri0000 + 16 * kHour);
    // Friday 17:00 -> Saturday 16:00 is not a business day -> Monday 16:00.
    CHECK(payments::nextSettlementDueEpoch(policy, kFri0000 + 17 * kHour) ==
          kFri0000 + 3 * kDay + 16 * kHour);
    // Saturday 09:00 -> today 16:00 (Sat) skipped -> Monday 16:00.
    CHECK(payments::nextSettlementDueEpoch(policy,
                                            kFri0000 + kDay + 9 * kHour) ==
          kFri0000 + 3 * kDay + 16 * kHour);
    // Sunday 09:00 -> Monday 16:00.
    CHECK(payments::nextSettlementDueEpoch(policy,
                                            kFri0000 + 2 * kDay + 9 * kHour) ==
          kFri0000 + 3 * kDay + 16 * kHour);
    // Monday 09:00 -> today 16:00.
    CHECK(payments::nextSettlementDueEpoch(policy,
                                            kFri0000 + 3 * kDay + 9 * kHour) ==
          kFri0000 + 3 * kDay + 16 * kHour);
}

DROGON_TEST(SettlementNoCalendarKeepsWeekendDue) {
    payments::SettlementPolicy policy;
    policy.schedule_type = "daily_cutoff";
    policy.cutoff_time = "16:00";
    // business_day_calendar empty (legacy behaviour, pinned by Phase 3 tests)
    CHECK(payments::nextSettlementDueEpoch(policy, kFri0000 + 17 * kHour) ==
          kFri0000 + kDay + 16 * kHour);
}

DROGON_TEST(SettlementIntervalBusinessDaySkips) {
    payments::SettlementPolicy policy;
    policy.schedule_type = "interval";
    policy.interval_minutes = 120;
    policy.business_day_calendar = "GH";
    // Saturday 10:07 -> boundary Sat 12:00 -> Monday 12:00.
    const int64_t saturday10 = kFri0000 + kDay + 10 * kHour + 7 * 60;
    CHECK(payments::nextSettlementDueEpoch(policy, saturday10) ==
          saturday10 - 7 * 60 + 2 * kHour + 2 * kDay);
    // Wednesday 10:07 -> 12:00 same day.
    const int64_t wed = kFri0000 - 2 * kDay + 10 * kHour + 7 * 60;
    CHECK(payments::nextSettlementDueEpoch(policy, wed) ==
          kFri0000 - 2 * kDay + 12 * kHour);
}

DROGON_TEST(ReconClassifyLineCases) {
    using recon::LineClass;
    CHECK(recon::classifyLine(true, 1000, "GHS", 1000, "GHS") ==
          LineClass::kMatched);
    CHECK(recon::classifyLine(true, 1000, "GHS", 1007, "GHS") ==
          LineClass::kMismatched);
    CHECK(recon::classifyLine(true, 1000, "GHS", 1000, "USD") ==
          LineClass::kMismatched);
    CHECK(recon::classifyLine(false, 0, "", 555, "GHS") ==
          LineClass::kUnmatched);
}

DROGON_TEST(ReconReportCsvRender) {
    recon::ReconReport rep;
    rep.gatewayId = "mock";
    rep.from = "2026-01-01";
    rep.to = "2026-01-31";
    rep.internalCount = 10;
    rep.internalGrossMinor = 50000;
    rep.matchedCount = 8;
    rep.mismatchedCount = 1;
    rep.unmatchedCount = 1;
    rep.missingCount = 2;
    rep.openBreaks = 3;
    rep.resolvedBreaks = 4;
    const std::string csv = recon::reconciliationReportToCsv(rep);
    CHECK(contains(csv, "# gateway_id,mock"));
    CHECK(contains(csv, "matched_count,8"));
    CHECK(contains(csv, "open_breaks,3"));
    CHECK(contains(csv, "missing_in_statement_count,2"));
}

DROGON_TEST(ReportingCsvRenders) {
    reporting::ReportWindow window{"2026-12-01", "2026-12-31"};

    reporting::CashFlowRow cf;
    cf.railId = "mock";
    cf.currency = "GHS";
    cf.inflowCount = 3;
    cf.inflowGrossMinor = 83000;
    cf.inflowFeeMinor = 830;
    const std::string cfCsv =
        reporting::cashFlowToCsv({cf}, window);
    CHECK(contains(cfCsv, "inflow_gross_minor"));
    CHECK(contains(cfCsv, "mock,GHS,3,83000,830,0,0,0"));

    reporting::FeeRow fee;
    fee.day = "2026-12-29";
    fee.railId = "mock";
    fee.inflowFeeMinor = 830;
    fee.payoutFeeMinor = 50;
    fee.totalFeeMinor = 880;
    const std::string feeCsv = reporting::feeReportToCsv({fee}, window);
    CHECK(contains(feeCsv, "2026-12-29,mock,830,50,880"));

    reporting::SettlementReportRow sr;
    sr.gatewayId = "(all rails)";
    sr.currency = "GHS";
    sr.batches = 2;
    sr.grossMinor = 100000;
    sr.feeMinor = 1000;
    sr.netMinor = 99000;
    sr.txnCount = 4;
    const std::string srCsv =
        reporting::settlementReportToCsv({sr}, window);
    CHECK(contains(srCsv, "gross_minor,fee_minor,net_minor"));
    CHECK(contains(srCsv, "99000,4"));

    reporting::VolumeRow vol;
    vol.merchantId = "m-1";
    vol.merchantCode = "acme";
    vol.inflowCount = 3;
    vol.inflowGrossMinor = 83000;
    const std::string volCsv = reporting::volumeReportToCsv({vol}, window);
    CHECK(contains(volCsv, "m-1,acme,3,83000,0,0"));
}
