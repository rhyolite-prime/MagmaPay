#include <drogon/drogon_test.h>
#include "../core/payments/BeneficiaryService.h"

using namespace magmapay::beneficiaries;

namespace {

void checkMsisdn(const char* raw, const char* wantNormalized,
                 const char* wantNetwork) {
    std::string normalized, network;
    CHECK(normalizeMsisdn(raw, normalized, network));
    CHECK(normalized == wantNormalized);
    CHECK(network == wantNetwork);
}

void checkMsisdnInvalid(const char* raw) {
    std::string normalized, network;
    CHECK(!normalizeMsisdn(raw, normalized, network));
}

}  // namespace

DROGON_TEST(PayoutMsisdnNormalizationTest) {
    // Local 0XXXXXXXXX form.
    checkMsisdn("0244123456", "233244123456", "mtn");
    checkMsisdn("0204123456", "233204123456", "vodafone");
    checkMsisdn("0274123456", "233274123456", "airteltigo");
    // International forms.
    checkMsisdn("+233244123456", "233244123456", "mtn");
    checkMsisdn("233504123456", "233504123456", "vodafone");
    checkMsisdn("233564123456", "233564123456", "airteltigo");
    // Separators are ignored.
    checkMsisdn("024 412-3456", "233244123456", "mtn");
    checkMsisdn("+233 55 412 3456", "233554123456", "mtn");
    // Known MTN prefixes.
    checkMsisdn("0254123456", "233254123456", "mtn");
    checkMsisdn("0294123456", "233294123456", "mtn");
    checkMsisdn("0534123456", "233534123456", "mtn");
    checkMsisdn("0594123456", "233594123456", "mtn");
}

DROGON_TEST(PayoutMsisdnInvalidTest) {
    checkMsisdnInvalid("");              // empty
    checkMsisdnInvalid("024412345");     // too short (9 digits)
    checkMsisdnInvalid("02441234567");   // too long (11 digits)
    checkMsisdnInvalid("244123456");     // bare national number, no trunk/country
    checkMsisdnInvalid("0144123456");    // unknown 01 prefix
    checkMsisdnInvalid("0234123456");    // unknown 23 prefix
    checkMsisdnInvalid("02441abcde");    // letters
    checkMsisdnInvalid("+23324412345");  // short international
    checkMsisdnInvalid("2332441234567"); // long international
    checkMsisdnInvalid("+999244123456"); // wrong country code
}

DROGON_TEST(PayoutBankAccountTest) {
    CHECK(normalizeBankAccount("01234567") == "01234567");            // 8 digits min
    CHECK(normalizeBankAccount("12345678901234567890") ==
          "12345678901234567890");                                    // 20 digits max
    CHECK(normalizeBankAccount("0123 4567-89") == "0123456789");      // separators stripped
    CHECK(normalizeBankAccount("0123456").empty());                   // 7 digits
    CHECK(normalizeBankAccount("123456789012345678901").empty());     // 21 digits
    CHECK(normalizeBankAccount("01234abc89").empty());                // letters
    CHECK(normalizeBankAccount("").empty());
    CHECK(normalizeBankAccount("+233244123456").empty());             // '+' not allowed
}
