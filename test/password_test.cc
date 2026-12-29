#include <drogon/drogon_test.h>
#include "../core/auth/PasswordHasher.h"

using namespace magmapay::auth;

DROGON_TEST(PasswordHashRoundtripTest) {
    const std::string stored = hashPassword("Admin12345!");
    CHECK(stored.rfind("pbkdf2_sha256$210000$", 0) == 0);
    CHECK(verifyPassword("Admin12345!", stored));
    CHECK(!verifyPassword("admin12345!", stored));
    CHECK(!verifyPassword("", stored));
}

DROGON_TEST(PasswordHashSaltAndMalformedTest) {
    const std::string a = hashPassword("same-password");
    const std::string b = hashPassword("same-password");
    CHECK(a != b);  // random salt per hash
    CHECK(verifyPassword("same-password", a));
    CHECK(verifyPassword("same-password", b));
    // Malformed stored values fail closed.
    CHECK(!verifyPassword("x", ""));
    CHECK(!verifyPassword("x", "garbage"));
    CHECK(!verifyPassword("x", "pbkdf2_sha256$abc$zz$yy"));
    CHECK(!verifyPassword("x", "bcrypt$210000$00$00"));
}
