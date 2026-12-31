#include <drogon/drogon_test.h>
#include "controllers/HealthCtrl.h"

DROGON_TEST(HealthCtrlBaseJsonTest)
{
    const auto body = magmapay::HealthCtrl::baseHealthJson();
    REQUIRE(body["status"].asString() == "ok");
    REQUIRE(body["service"].asString() == "MagmaPay");
    REQUIRE(!body["version"].asString().empty());
}
