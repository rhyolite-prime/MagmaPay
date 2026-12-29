#include "../core/portal/StatementService.h"
#include <drogon/drogon_test.h>

using namespace magmapay::portal;

namespace {

Json::Value sampleStatement() {
    Json::Value st;
    st["merchantId"] = "m-1";
    st["walletId"] = "w-1";
    st["currency"] = "GHS";
    Json::Value period;
    period["from"] = "2026-12-01";
    period["to"] = "2026-12-31";
    st["period"] = period;
    st["openingBalanceMinor"] = 1000;
    st["closingBalanceMinor"] = 2500;
    st["totalInMinor"] = 2000;
    st["totalOutMinor"] = 500;
    Json::Value lines(Json::arrayValue);
    Json::Value a;
    a["createdAt"] = "2026-12-02 10:00:00+00";
    a["reference"] = "INV,2026";
    a["direction"] = "credit";
    a["amountMinor"] = 2000;
    a["balanceAfterMinor"] = 3000;
    a["transactionId"] = "t-1";
    a["idempotencyKey"] = "k1";
    lines.append(a);
    Json::Value b;
    b["createdAt"] = "2026-12-03 11:00:00+00";
    b["reference"] = "payout";
    b["direction"] = "debit";
    b["amountMinor"] = 500;
    b["balanceAfterMinor"] = Json::nullValue;
    b["transactionId"] = "t-2";
    b["idempotencyKey"] = "k2";
    lines.append(b);
    st["lines"] = lines;
    return st;
}

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

}  // namespace

DROGON_TEST(StatementCsvSummaryAndEscaping) {
    const std::string csv = statementToCsv(sampleStatement());
    CHECK(contains(csv, "# MagmaPay statement"));
    CHECK(contains(csv, "# opening_balance_minor,1000"));
    CHECK(contains(csv, "# closing_balance_minor,2500"));
    CHECK(contains(csv, "# total_in_minor,2000"));
    CHECK(contains(csv, "# total_out_minor,500"));
    CHECK(contains(csv, "created_at,reference,direction,amount_minor,"
                        "balance_after_minor,transaction_id,idempotency_key"));
    // Comma-bearing reference must be quoted.
    CHECK(contains(csv, "\"INV,2026\",credit,2000,3000,t-1,k1"));
    // Null balance renders as an empty field.
    CHECK(contains(csv, "2026-12-03 11:00:00+00,payout,debit,500,,t-2,k2"));
}

DROGON_TEST(StatementCsvEmptyLines) {
    Json::Value st;
    st["merchantId"] = "m-1";
    st["walletId"] = "w-1";
    st["currency"] = "GHS";
    st["period"] = Json::Value(Json::objectValue);
    st["openingBalanceMinor"] = 0;
    st["closingBalanceMinor"] = 0;
    st["totalInMinor"] = 0;
    st["totalOutMinor"] = 0;
    st["lines"] = Json::Value(Json::arrayValue);
    const std::string csv = statementToCsv(st);
    CHECK(contains(csv, "idempotency_key\n"));
    CHECK(csv.size() > 0);
    CHECK(csv.back() == '\n');
}
