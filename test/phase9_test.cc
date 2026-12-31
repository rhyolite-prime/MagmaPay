// Phase 9 (FR-1.4): additional rail adapters (Vodafone/Telecel, AirtelTigo,
// GhIPSS, card PSP) ship as conforming stubs seeded disabled. They must fail
// closed until sandbox validation: operations throw a retryable
// gateway_not_configured (router falls back), health probes report down and
// webhook verification always fails. Enabling a validated rail later is a
// configuration change, not a core change.
#include <drogon/drogon_test.h>
#include "../gateways/registry/GatewayRegistry.h"
#include <future>
#include <stdexcept>
#include <string>

using namespace magmapay::gateway;

namespace {

template <typename T>
T waitFor(drogon::Task<T> task) {
    std::promise<T> promise;
    auto future = promise.get_future();
    drogon::async_run([task = std::move(task), &promise]() mutable
                          -> drogon::Task<void> {
        try {
            promise.set_value(co_await task);
        } catch (...) {
            promise.set_exception(std::current_exception());
        }
    });
    return future.get();
}

GatewayConfig stubCfg(const std::string& type) {
    GatewayConfig cfg;
    cfg.id = type;
    cfg.type = type;
    cfg.name = type;
    cfg.credential_ref = "gateway." + type;
    cfg.currency = "GHS";
    cfg.enabled = true;  // even when enabled, an unvalidated stub fails closed
    return cfg;
}

template <typename F>
std::string gatewayErrorCodeOf(F&& f) {
    try {
        f();
    } catch (const GatewayError& e) {
        return e.code();
    }
    return "";
}

}  // namespace

DROGON_TEST(Phase9RailStubFactoryTest) {
    const char* types[] = {"vodafone", "airteltigo", "ghipss", "card"};
    for (const char* type : types) {
        auto cfg = stubCfg(type);
        auto adapter = GatewayRegistry::createAdapter(cfg);
        REQUIRE(adapter != nullptr);
        adapter->configure(cfg);
        CHECK(adapter->config().id == cfg.id);
        CHECK(adapter->config().type == cfg.type);
    }
}

DROGON_TEST(Phase9RailStubsFailClosedTest) {
    const char* types[] = {"vodafone", "airteltigo", "ghipss", "card"};
    InflowRequest inflow;
    inflow.amount_minor = 1000;
    PayoutRequest payout;
    payout.amount_minor = 1000;
    for (const char* type : types) {
        auto cfg = stubCfg(type);
        auto adapter = GatewayRegistry::createAdapter(cfg);
        REQUIRE(adapter != nullptr);
        adapter->configure(cfg);

        CHECK(gatewayErrorCodeOf([&] { waitFor(adapter->initiateInflow(inflow)); }) ==
              "gateway_not_configured");
        CHECK(gatewayErrorCodeOf([&] { waitFor(adapter->initiatePayout(payout)); }) ==
              "gateway_not_configured");
        CHECK(gatewayErrorCodeOf([&] { waitFor(adapter->checkStatus("x")); }) ==
              "gateway_not_configured");
        CHECK(waitFor(adapter->probeHealth()) == false);

        WebhookPayload payload;
        payload.raw_body = "{}";
        CHECK(adapter->verifyWebhook(payload) == false);
        const auto parsed = adapter->parseWebhook("{}", "sig");
        CHECK(parsed.status_hint == CanonicalStatus::Unknown);
    }
}
