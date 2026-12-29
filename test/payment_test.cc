#include <drogon/drogon_test.h>
#include "../core/payments/PaymentService.h"

using namespace magmapay::payments;

namespace {
// 2026-12-29 13:57:00 UTC (a Tuesday).
constexpr int64_t kNow = 1798552620;
}  // namespace

DROGON_TEST(PaymentFeeTest) {
    CHECK(computeFeeMinor(10000, 150) == 150);
    CHECK(computeFeeMinor(3333, 150) == 50);   // 49.995 -> half-up 50
    CHECK(computeFeeMinor(100, 180) == 2);     // 1.8 -> 2
    CHECK(computeFeeMinor(10, 210) == 0);      // 0.21 -> 0
    CHECK(computeFeeMinor(100, 15000) == 100); // capped at amount
    CHECK(computeFeeMinor(0, 150) == 0);
    CHECK(computeFeeMinor(5000, 0) == 0);
    CHECK(computeFeeMinor(-100, 150) == 0);
}

DROGON_TEST(PaymentSettlementIntervalTest) {
    SettlementPolicy policy;
    policy.schedule_type = "interval";
    policy.interval_minutes = 120;
    // 13:57 -> next 2h boundary 14:00.
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798552800);
    // Exactly on a boundary stays on it (due immediately).
    CHECK(nextSettlementDueEpoch(policy, 1798552800) == 1798552800);
    // Hold shifts first, then aligns: 13:57 + 45m = 14:42 -> 16:00.
    policy.hold_minutes = 45;
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798560000);
}

DROGON_TEST(PaymentSettlementDailyCutoffTest) {
    SettlementPolicy policy;
    policy.schedule_type = "daily_cutoff";
    policy.cutoff_time = "16:00";
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798560000);  // today 16:00
    policy.cutoff_time = "09:00";
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798621200);  // tomorrow 09:00
    policy.cutoff_time = "13:57";  // == now: strictly-after rule -> tomorrow
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798639020);
    policy.cutoff_time = "garbage";  // invalid -> 2h interval fallback
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798552800);
}

DROGON_TEST(PaymentSettlementCronTest) {
    SettlementPolicy policy;
    policy.schedule_type = "cron";
    policy.cron_expr = "*/15 * * * *";
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798552800);  // 14:00
    policy.cron_expr = "0 9 * * *";
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798621200);  // tomorrow 09:00
    policy.cron_expr = "30 8 * * 1";  // Mondays 08:30 -> 2027-01-04
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1799051400);
    policy.cron_expr = "0 0 1 * *";  // 1st of month -> 2027-01-01 00:00
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798761600);
    policy.cron_expr = "not a cron";  // invalid -> 2h interval fallback
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798552800);
    policy.cron_expr = "61 * * * *";  // out-of-range minute -> fallback
    CHECK(nextSettlementDueEpoch(policy, kNow) == 1798552800);
}

DROGON_TEST(PaymentSettlementImmediateTest) {
    SettlementPolicy policy;
    policy.schedule_type = "unknown_type";
    policy.hold_minutes = 30;
    CHECK(nextSettlementDueEpoch(policy, kNow) == kNow + 1800);
}
