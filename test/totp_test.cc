#include <drogon/drogon_test.h>
#include "../core/auth/TotpService.h"

using namespace magmapay::auth::totp;

namespace {
// RFC 4226/6238 SHA-1 seed, as raw bytes.
const std::string kRfcSecret = "12345678901234567890";
}  // namespace

DROGON_TEST(TotpRfc6238VectorsTest) {
    // RFC 6238 Appendix B (SHA-1, 6-digit truncation of the 8-digit codes).
    CHECK(codeAtCounter(kRfcSecret, 1) == "287082");          // T = 59
    CHECK(codeAtCounter(kRfcSecret, 37037037) == "050471");   // T = 1111111111
    CHECK(codeAtCounter(kRfcSecret, 41152263) == "005924");   // T = 1234567890
    CHECK(codeAtCounter(kRfcSecret, 66666666) == "279037");   // T = 2000000000
}

DROGON_TEST(TotpVerifyCounterSkewTest) {
    // Counter 1 code at T=59.
    CHECK(verifyCounter(kRfcSecret, "287082", 59) == 1);
    // ±1 step skew: same code still accepted one step either side.
    CHECK(verifyCounter(kRfcSecret, "287082", 89) == 1);   // counter 2 - 1
    CHECK(verifyCounter(kRfcSecret, "287082", 29) == 1);   // counter 0 + 1
    // Two steps away and wrong codes are rejected.
    CHECK(verifyCounter(kRfcSecret, "287082", 119) == -1);
    CHECK(verifyCounter(kRfcSecret, "000000", 59) == -1);
    CHECK(verifyCounter(kRfcSecret, "28708", 59) == -1);  // too short
    CHECK(verifyCounter(kRfcSecret, "2870822", 59) == -1);  // too long
}

DROGON_TEST(TotpBase32Test) {
    // RFC 4648 vectors (no padding).
    CHECK(base32Encode("") == "");
    CHECK(base32Encode("f") == "MY");
    CHECK(base32Encode("fo") == "MZXQ");
    CHECK(base32Encode("foo") == "MZXW6");
    CHECK(base32Encode("foob") == "MZXW6YQ");
    CHECK(base32Encode("fooba") == "MZXW6YTB");
    CHECK(base32Encode("foobar") == "MZXW6YTBOI");
    CHECK(base32Encode(kRfcSecret) == "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ");
    std::string out;
    REQUIRE(base32Decode("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", out));
    CHECK(out == kRfcSecret);
    REQUIRE(base32Decode("MZXW6YTBOI", out));
    CHECK(out == "foobar");
    REQUIRE(base32Decode("MY", out));
    CHECK(out == "f");
    CHECK(!base32Decode("MZXW6YTBO!", out));  // invalid character
    CHECK(!base32Decode("M", out));           // impossible length
}

DROGON_TEST(TotpGenerateSecretTest) {
    const std::string a = generateSecretBase32();
    const std::string b = generateSecretBase32();
    CHECK(a.size() == 32);  // 20 bytes, no padding
    CHECK(a != b);
    std::string raw;
    REQUIRE(base32Decode(a, raw));
    CHECK(raw.size() == 20);
}

DROGON_TEST(TotpOtpauthUriTest) {
    const std::string uri =
        otpauthUri("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", "MagmaPay", "admin@x.local");
    CHECK(uri.rfind("otpauth://totp/", 0) == 0);
    CHECK(uri.find("GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ") != std::string::npos);
    CHECK(uri.find("MagmaPay") != std::string::npos);
}
