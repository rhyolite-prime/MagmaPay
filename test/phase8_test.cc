#include "../core/audit/AuditService.h"
#include "../core/auth/TotpService.h"
#include "../core/compliance/KycPolicy.h"
#include "../core/compliance/MonitoringRules.h"
#include "../core/compliance/ReturnsCalc.h"
#include "../core/compliance/ScreeningMatcher.h"
#include <drogon/drogon_test.h>
#include <cstdlib>

using namespace magmapay;
using namespace magmapay::compliance;

namespace {

std::vector<ScreeningEntry> sampleEntries() {
    ScreeningEntry volkov;
    volkov.id = "e1";
    volkov.source = "TEST";
    volkov.entryType = "individual";
    volkov.name = "Ivan Sergeyevich Volkov";
    volkov.aliases = {"Ivan Volkov"};
    volkov.active = true;

    ScreeningEntry freight;
    freight.id = "e2";
    freight.source = "UN";
    freight.entryType = "entity";
    freight.name = "Shadow Freight Trading LLC";
    freight.active = true;

    ScreeningEntry pep;
    pep.id = "e3";
    pep.source = "PEP-GH";
    pep.entryType = "individual";
    pep.name = "Prosperity Mensah";
    pep.active = true;

    ScreeningEntry inactive = volkov;
    inactive.id = "e4";
    inactive.active = false;
    inactive.name = "Inactive Person";

    return {volkov, freight, pep, inactive};
}

std::vector<TxnPoint> points(std::initializer_list<int64_t> amounts,
                             int64_t atEpoch) {
    std::vector<TxnPoint> out;
    int i = 0;
    for (int64_t amt : amounts) {
        out.push_back(TxnPoint{atEpoch, amt, "t" + std::to_string(i++)});
    }
    return out;
}

}  // namespace

DROGON_TEST(ScreeningNormalize) {
    CHECK(normalizeScreeningName("  ivan   VOLKOV!! ") == "IVAN VOLKOV");
    CHECK(normalizeScreeningName("Osei-Bonsu, K.") == "OSEI BONSU K");
    CHECK(normalizeScreeningName("") == "");
    CHECK(normalizeScreeningName("!!!") == "");
}

DROGON_TEST(ScreeningMatches) {
    const auto entries = sampleEntries();

    // Exact (case/punctuation-insensitive).
    auto m = screenCandidate(entries, "ivan sergeyevich volkov");
    CHECK(m.matched);
    CHECK(m.scoreBps == 10000);
    CHECK(m.kind == "sanctions");
    CHECK(m.entryId == "e1");

    // Token containment via alias-less dropped middle name.
    m = screenCandidate(entries, "Ivan S Volkov");
    CHECK(m.matched);

    // Typo tolerance via Levenshtein ratio.
    m = screenCandidate(entries, "Shadow Freight Trdading LLC");
    CHECK(m.matched);
    CHECK(m.entryId == "e2");

    // PEP entries match as pep (flagged), not sanctions.
    m = screenCandidate(entries, "PROSPERITY MENSAH");
    CHECK(m.matched);
    CHECK(m.kind == "pep");

    // Unrelated names and inactive entries never match.
    CHECK(!screenCandidate(entries, "Acme Ghana Limited").matched);
    CHECK(!screenCandidate(entries, "Inactive Person").matched);
    CHECK(!screenCandidate(entries, "").matched);

    // Low similarity stays below the 8500 bps bar.
    CHECK(nameSimilarityBps("IVAN VOLKOV", "IVAN VOLKOV") == 10000);
    CHECK(nameSimilarityBps("ACME LTD", "GLOBEX LTD") < 8500);
}

DROGON_TEST(MonitoringVelocityRules) {
    MonitoringRuleDef count;
    count.code = "velocity_count_1h";
    count.metric = "txn_count";
    count.windowSeconds = 3600;
    count.thresholdCount = 2;

    const int64_t now = 1800000000;
    auto txns = points({100, 200, 300}, now - 60);
    auto breaches = evaluateMonitoringRule(count, txns, now);
    CHECK(breaches.size() == 1);
    CHECK(breaches[0].observedCount == 3);

    // Transactions older than the window do not count.
    txns = points({100, 200, 300}, now - 7200);
    CHECK(evaluateMonitoringRule(count, txns, now).empty());

    MonitoringRuleDef sum;
    sum.code = "velocity_sum_1h";
    sum.metric = "txn_sum";
    sum.windowSeconds = 3600;
    sum.thresholdMinor = 1000;
    txns = points({600, 600}, now - 10);
    breaches = evaluateMonitoringRule(sum, txns, now);
    CHECK(breaches.size() == 1);
    CHECK(breaches[0].observedMinor == 1200);

    // Exactly at threshold is not a breach ("more than").
    txns = points({500, 500}, now - 10);
    CHECK(evaluateMonitoringRule(sum, txns, now).empty());
}

DROGON_TEST(MonitoringLargeAndStructuring) {
    const int64_t now = 1800000000;

    MonitoringRuleDef large;
    large.code = "large_single_txn";
    large.metric = "single_amount";
    large.windowSeconds = 3600;
    large.thresholdMinor = 5000000;
    auto txns = points({100, 6000000}, now - 30);
    auto breaches = evaluateMonitoringRule(large, txns, now);
    CHECK(breaches.size() == 1);
    CHECK(breaches[0].observedCount == 1);
    CHECK(breaches[0].observedMinor == 6000000);

    MonitoringRuleDef str;
    str.code = "structuring_15m";
    str.metric = "structuring";
    str.windowSeconds = 900;
    str.thresholdCount = 8;
    str.thresholdMinor = 5000000;
    str.maxSingleMinor = 1000000;

    // 8 sub-cap transactions totalling above the sum threshold.
    txns = points({900000, 900000, 900000, 900000, 900000, 900000, 900000,
                   900000},
                  now - 60);
    breaches = evaluateMonitoringRule(str, txns, now);
    CHECK(breaches.size() == 1);
    CHECK(breaches[0].observedCount == 8);
    CHECK(breaches[0].observedMinor == 7200000);

    // One transaction at/above the cap breaks the pattern (it is a
    // "large" event, not structuring) and 7 remaining is too few.
    txns = points({900000, 900000, 900000, 900000, 900000, 900000, 900000,
                   5000000},
                  now - 60);
    CHECK(evaluateMonitoringRule(str, txns, now).empty());

    // Dedupe keys are stable inside a window bucket and roll over after.
    const std::string k1 = monitoringDedupeKey("velocity_count_1h", "m1",
                                               now, 3600);
    const std::string k2 = monitoringDedupeKey("velocity_count_1h", "m1",
                                               now + 10, 3600);
    const std::string k3 = monitoringDedupeKey("velocity_count_1h", "m1",
                                               now + 3600, 3600);
    CHECK(k1 == k2);
    CHECK(k1 != k3);
}

DROGON_TEST(ReturnDueDates) {
    Json::Value tenth;
    tenth["day_of_month"] = 10;
    // Monthly November 2026 return due 10 Dec 2026.
    CHECK(dueDateFor("monthly", tenth, "2026-11-01", "2026-11-30") ==
          "2026-12-10");
    // Quarterly Q1 2026 due 10 Apr 2026.
    CHECK(dueDateFor("quarterly", tenth, "2026-01-01", "2026-03-31") ==
          "2026-04-10");
    // Annual 2026 due 10 Jan 2027.
    CHECK(dueDateFor("annual", tenth, "2026-01-01", "2026-12-31") ==
          "2027-01-10");

    Json::Value nextDay;
    nextDay["days_after_period_end"] = 1;
    CHECK(dueDateFor("daily", nextDay, "2026-12-29", "2026-12-29") ==
          "2026-12-30");

    Json::Value empty(Json::objectValue);
    CHECK(dueDateFor("daily", empty, "2026-12-29", "2026-12-29") ==
          "2026-12-30");

    // Weekly: period ends Sunday 2026-12-27; +1 day = Monday 28th; the
    // Wednesday rule advances to 2026-12-30.
    Json::Value weekly;
    weekly["days_after_period_end"] = 1;
    weekly["weekday"] = 3;
    CHECK(weekdayFromDays(daysFromCivil(2026, 12, 27)) == 0);  // Sunday
    CHECK(dueDateFor("weekly", weekly, "2026-12-21", "2026-12-27") ==
          "2026-12-30");

    // Leap handling: Feb 2024 has 29 days; due day 31 clamps to month end.
    Json::Value thirtyFirst;
    thirtyFirst["day_of_month"] = 31;
    CHECK(dueDateFor("monthly", thirtyFirst, "2024-02-01", "2024-02-29") ==
          "2024-03-31");
    CHECK(daysInMonth(2024, 2) == 29);
    CHECK(daysInMonth(2026, 2) == 28);
}

DROGON_TEST(ReturnChecksumCanonical) {
    Json::Value a, b;
    a["b"] = 1;
    a["a"] = Json::Value("x");
    b["a"] = Json::Value("x");
    b["b"] = 1;
    CHECK(canonicalJson(a) == "{\"a\":\"x\",\"b\":1}");
    CHECK(snapshotChecksum(a).size() == 64);
    CHECK(snapshotChecksum(a) == snapshotChecksum(b));

    Json::Value c = b;
    c["b"] = 2;
    CHECK(snapshotChecksum(a) != snapshotChecksum(c));

    Json::Value nested;
    nested["totals"]["count"] = 5;
    nested["totals"]["amountMinor"] = Json::Int64(1234567890123LL);
    CHECK(canonicalJson(nested) ==
          "{\"totals\":{\"amountMinor\":1234567890123,\"count\":5}}");
}

DROGON_TEST(KycPolicyMatrix) {
    CHECK(requiredDocumentsForTier("individual").size() == 2);
    CHECK(requiredDocumentsForTier("sole_proprietor").size() == 4);
    CHECK(requiredDocumentsForTier("registered_company").size() == 4);
    CHECK(validKycDocumentType("national_id"));
    CHECK(!validKycDocumentType("library_card"));

    // Unapproved companies are capped like individuals.
    const TierLimits unapproved = tierLimitDefaults("registered_company", false);
    CHECK(unapproved.perTxnMaxMinor == 1000000);
    CHECK(unapproved.dailyMinor == 5000000);

    // Approved company: unlimited by default.
    const TierLimits company = tierLimitDefaults("registered_company", true);
    CHECK(company.perTxnMaxMinor == 0);
    CHECK(company.dailyMinor == 0);

    const TierLimits sole = tierLimitDefaults("sole_proprietor", true);
    CHECK(sole.perTxnMaxMinor == 10000000);
    CHECK(sole.dailyMinor == 50000000);

    CHECK(kycBlocksTransactions("rejected"));
    CHECK(kycBlocksTransactions("suspended"));
    CHECK(!kycBlocksTransactions("approved"));
    CHECK(!kycBlocksTransactions("draft"));
    CHECK(!kycBlocksTransactions("under_review"));
}

DROGON_TEST(AuditPiiRedaction) {
    Json::Value v;
    v["email"] = "staff@acme.test";
    v["phone"] = "233244123456";
    v["passwordHash"] = "pbkdf2_sha256$210000$abc$def";
    v["beneficiary"]["accountNumber"] = "00112233445566";
    v["beneficiary"]["name"] = "Ama Serwaa";  // names are KEPT (operational)
    v["nested"] = Json::Value(Json::arrayValue);
    Json::Value inner;
    inner["totpSecret"] = "JBSWY3DPEHPK3PXP";
    inner["amountMinor"] = 5000;
    v["nested"].append(inner);

    const Json::Value r = audit::redactPii(v);
    CHECK(r["email"].asString().find("staff@acme.test") == std::string::npos);
    CHECK(r["email"].asString().find("@acme.test") != std::string::npos);
    CHECK(r["phone"].asString().find("233244") == std::string::npos);
    CHECK(r["phone"].asString().size() >= 2);
    CHECK(r["passwordHash"].asString() == "***");
    CHECK(r["beneficiary"]["accountNumber"].asString().find("001122") ==
          std::string::npos);
    CHECK(r["beneficiary"]["name"].asString() == "Ama Serwaa");
    CHECK(r["nested"][0]["totpSecret"].asString() == "***");
    CHECK(r["nested"][0]["amountMinor"].asInt64() == 5000);
    // Input untouched.
    CHECK(v["email"].asString() == "staff@acme.test");
}

DROGON_TEST(TotpKeyEnvOverride) {
    setenv("MAGMAPAY_TOTP_KEY",
           "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
           1);
    bool threw = false;
    std::string key;
    try {
        key = auth::totp::encryptionKeyHex();
    } catch (...) {
        threw = true;
    }
    unsetenv("MAGMAPAY_TOTP_KEY");
    CHECK(!threw);
    CHECK(key ==
          "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
}
