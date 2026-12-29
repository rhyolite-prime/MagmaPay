#include <drogon/drogon_test.h>
#include "../core/auth/Crypto.h"

using namespace magmapay::crypto;

namespace {
std::string toHex(const std::string& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (unsigned char c : bytes) {
        out.push_back(kHex[c >> 4]);
        out.push_back(kHex[c & 0x0f]);
    }
    return out;
}
}  // namespace

DROGON_TEST(CryptoSha256Test) {
    // FIPS 180-4 known answers.
    CHECK(sha256Hex("") ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256Hex("abc") ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

DROGON_TEST(CryptoHmacTest) {
    // RFC 4231-style known answer (Wikipedia HMAC example).
    CHECK(toHex(hmacSha256("key", "The quick brown fox jumps over the lazy dog")) ==
          "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
}

DROGON_TEST(CryptoRandomAndCompareTest) {
    const std::string a = randomHex(16);
    const std::string b = randomHex(16);
    CHECK(a.size() == 32);
    CHECK(a != b);
    CHECK(constantTimeEquals("secret", "secret"));
    CHECK(!constantTimeEquals("secret", "secreT"));
    CHECK(!constantTimeEquals("secret", "secret!"));
    CHECK(!constantTimeEquals("", "x"));
}

DROGON_TEST(CryptoBase64UrlTest) {
    CHECK(base64UrlEncode("foobar") == "Zm9vYmFy");
    // Bytes that standard base64 renders with '+' and '/' must use '-'/'_'.
    const std::string raw = std::string("\xfb\xff\xfe", 3);
    CHECK(base64UrlEncode(raw) == "-__-");
    std::string out;
    REQUIRE(base64UrlDecode("-__-", out));
    CHECK(out == raw);
    REQUIRE(base64UrlDecode("Zm9vYmFy", out));
    CHECK(out == "foobar");
    CHECK(!base64UrlDecode("not!valid!", out));
    CHECK(!base64UrlDecode("A", out));  // length mod 4 == 1 is impossible
}
