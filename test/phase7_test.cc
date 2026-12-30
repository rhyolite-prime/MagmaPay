#include "../core/auth/ApiKeyService.h"
#include "../core/webhooks/WebhookService.h"
#include "../integrations/erp/ErpAdapter.h"
#include <drogon/drogon_test.h>

using namespace magmapay;

namespace {

bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

erp::ErpTxn sampleInflow() {
    erp::ErpTxn txn;
    txn.id = "11111111-1111-1111-1111-111111111111";
    txn.type = "inflow";
    txn.status = "succeeded";
    txn.amountMinor = 50000;
    txn.feeMinor = 500;
    txn.currency = "GHS";
    txn.externalRef = "mock:pay-1";
    txn.customerRef = "0244123456";
    txn.railId = "mock";
    txn.merchantId = "22222222-2222-2222-2222-222222222222";
    txn.date = "2026-12-29";
    return txn;
}

}  // namespace

DROGON_TEST(ApiKeyTokenParseCases) {
    auth::ParsedApiKeyToken parsed;
    CHECK(auth::parseApiKeyToken(
        "mp_live_0123456789ab_0123456789abcdef0123456789abcdef0123456789abcdef",
        parsed));
    CHECK(parsed.kind == "secret");
    CHECK(parsed.environment == "live");
    CHECK(parsed.lookup == "0123456789ab");

    CHECK(auth::parseApiKeyToken(
        "pk_test_abcdef012345_0123456789abcdef0123456789abcdef0123456789abcdef",
        parsed));
    CHECK(parsed.kind == "publishable");
    CHECK(parsed.environment == "sandbox");

    // JWTs and malformed tokens never parse as API keys.
    CHECK(!(auth::parseApiKeyToken("eyJhbGciOiJIUzI1NiJ9.payload.sig",
                                       parsed)));
    CHECK(!(auth::parseApiKeyToken("mp_live_short", parsed)));
    CHECK(!(auth::parseApiKeyToken(
        "mp_live_0123456789ab_nothexsecret-nothexsecret-nothex12", parsed)));
    CHECK(!(auth::parseApiKeyToken("", parsed)));
}

DROGON_TEST(ApiKeyHashAndScopes) {
    CHECK(auth::hashApiKeyToken(
              "mp_test_0123456789ab_0123456789abcdef0123456789abcdef0123456789abcdef") ==
          "d96ffcb719a91340ca919be2521a54fd73499e4ccda5b0ea7ca238dd0ec0a5ba");

    const auto scopes = auth::parseApiKeyScopes("read:transactions,write:payouts");
    CHECK(scopes.size() == 2);
    CHECK(auth::apiKeyScopeAllows(scopes, "read:transactions"));
    CHECK(auth::apiKeyScopeAllows(scopes, "write:payouts"));
    CHECK(!(auth::apiKeyScopeAllows(scopes, "write:payments")));
    CHECK(auth::apiKeyScopeAllows({"*"}, "manage:webhooks"));
    CHECK(auth::joinApiKeyScopes(scopes) == "read:transactions,write:payouts");
    CHECK(auth::validApiKeyScope("erp:export"));
    CHECK(!(auth::validApiKeyScope("admin:*")));
    CHECK(!(auth::validApiKeyScope("read:everything")));
}

DROGON_TEST(ApiKeyRateLimiterWindow) {
    auto& limiter = auth::ApiKeyRateLimiter::instance();
    limiter.resetForTests();
    CHECK(limiter.allow("k1", "m1", 2));
    CHECK(limiter.allow("k1", "m1", 2));
    CHECK(!(limiter.allow("k1", "m1", 2)));
    // A different key on the same merchant has its own bucket.
    CHECK(limiter.allow("k2", "m1", 2));
    limiter.resetForTests();
}

DROGON_TEST(WebhookSignatureVector) {
    const std::string body = "{\"id\":\"d1\",\"type\":\"payment.succeeded\"}";
    const std::string header =
        webhooks::signWebhookHeader("whsec_testsecret", 1798761600, body);
    CHECK(header ==
          "t=1798761600,v1=5cdbd3da65f313575f22f05bd61449c8c99c43287aff5fa018dc483cd7c05138");
    CHECK(webhooks::verifyWebhookHeader("whsec_testsecret", 1798761600, body,
                                        header));
    CHECK(!(webhooks::verifyWebhookHeader(
        "whsec_testsecret", 1798761600, body + " ", header)));
    CHECK(!(webhooks::verifyWebhookHeader("whsec_other", 1798761600, body,
                                              header)));
    CHECK(!(webhooks::verifyWebhookHeader("whsec_testsecret", 1798761601,
                                              body, header)));
}

DROGON_TEST(WebhookBackoffSchedule) {
    CHECK(webhooks::backoffSecondsForAttempt(1) == 15);
    CHECK(webhooks::backoffSecondsForAttempt(2) == 30);
    CHECK(webhooks::backoffSecondsForAttempt(3) == 60);
    CHECK(webhooks::backoffSecondsForAttempt(4) == 300);
    CHECK(webhooks::backoffSecondsForAttempt(7) == 7200);
    CHECK(webhooks::backoffSecondsForAttempt(99) == 7200);
    CHECK(webhooks::validWebhookEvent("payment.succeeded"));
    CHECK(webhooks::validWebhookEvent("*"));
    CHECK(!(webhooks::validWebhookEvent("payment.refunded")));
}

DROGON_TEST(ErpGenericMapping) {
    const Json::Value rec =
        erp::mapTransaction(sampleInflow(), "generic", Json::Value());
    CHECK(rec["reference"].asString() == "mock:pay-1");
    CHECK(rec["amount_minor"].asInt64() == 50000);
    CHECK(rec["fee_minor"].asInt64() == 500);
    CHECK(rec["net_minor"].asInt64() == 49500);
    CHECK(rec["currency"].asString() == "GHS");
}

DROGON_TEST(ErpProviderMappings) {
    const erp::ErpTxn txn = sampleInflow();

    const Json::Value odoo = erp::mapTransaction(txn, "odoo", Json::Value());
    CHECK(odoo["ref"].asString() == "mock:pay-1");
    CHECK(odoo["journal"].asString() == "MISC");
    CHECK(odoo["line_ids"].size() == 2);
    CHECK(odoo["line_ids"][0]["debit_minor"].asInt64() == 49500);
    CHECK(odoo["line_ids"][1]["credit_minor"].asInt64() == 50000);

    const Json::Value qb =
        erp::mapTransaction(txn, "quickbooks", Json::Value());
    CHECK(qb["TxnType"].asString() == "SalesReceipt");
    CHECK(qb["DocNumber"].asString() == "mock:pay-1");
    CHECK(qb["TotalAmt"].asString() == "500.00");
    CHECK(qb["CurrencyCode"].asString() == "GHS");

    const Json::Value sage = erp::mapTransaction(txn, "sage", Json::Value());
    CHECK(sage["transaction_type"].asString() == "sales_receipt");
    CHECK(sage["nominal_code"].asString() == "400000");
    CHECK(sage["bank_nominal_code"].asString() == "101000");
}

DROGON_TEST(ErpFieldMappingRenames) {
    Json::Value mapping;
    mapping["reference"] = "ref";
    mapping["amount_minor"] = "amt";
    const Json::Value rec =
        erp::mapTransaction(sampleInflow(), "generic", mapping);
    CHECK(rec["ref"].asString() == "mock:pay-1");
    CHECK(rec["amt"].asInt64() == 50000);
    CHECK(!(rec.isMember("reference")));
    CHECK(!(rec.isMember("amount_minor")));
}

DROGON_TEST(ErpGlExportLines) {
    const erp::ErpTxn inflow = sampleInflow();
    const auto lines = erp::glLinesFor(inflow, "generic");
    CHECK(lines.size() == 3);  // bank net + fee + revenue gross
    CHECK(lines[0]["account_code"].asString() == "101000");
    CHECK(lines[0]["debit_minor"].asInt64() == 49500);
    CHECK(lines[1]["account_code"].asString() == "710000");
    CHECK(lines[1]["debit_minor"].asInt64() == 500);
    CHECK(lines[2]["account_code"].asString() == "400000");
    CHECK(lines[2]["credit_minor"].asInt64() == 50000);

    erp::ErpTxn payout = sampleInflow();
    payout.type = "payout";
    payout.amountMinor = 10000;
    payout.feeMinor = 100;
    const auto plines = erp::glLinesFor(payout, "odoo");
    CHECK(plines.size() == 3);
    CHECK(plines[0]["account_code"].asString() == "500000");
    CHECK(plines[2]["credit_minor"].asInt64() == 10100);
    CHECK(plines[0]["journal"].asString() == "MISC");

    const std::string csv = erp::glExportToCsv({inflow}, "generic");
    CHECK(contains(csv, "101000,Bank — Operating,49500,0"));
    CHECK(contains(csv, "400000,Customer receipts,0,50000"));
}

DROGON_TEST(ErpRecordsCsv) {
    const Json::Value rec = erp::mapTransaction(sampleInflow(), "generic",
                                                Json::Value());
    const std::string csv = erp::recordsToCsv({rec});
    CHECK(contains(csv, "amount_minor"));
    CHECK(contains(csv, "mock:pay-1"));
    CHECK(contains(csv, "49500"));
    CHECK(erp::minorToMajorString(1050) == "10.50");
    CHECK(erp::minorToMajorString(5) == "0.05");
    CHECK(erp::minorToMajorString(0) == "0.00");
}
