#include <drogon/drogon_test.h>
#include "../gateways/flutterwave/FlutterwaveAdapter.h"
#include "../gateways/hubtel/HubtelAdapter.h"
#include "../gateways/mock/MockGatewayAdapter.h"
#include "../gateways/mtn/MtnMoMoAdapter.h"
#include "../gateways/paystack/PaystackAdapter.h"
#include "../gateways/registry/GatewayRegistry.h"
#include "../gateways/registry/GatewayRouter.h"
#include <algorithm>
#include <cstdlib>
#include <future>
#include <stdexcept>

using namespace magmapay::gateway;

namespace {

// Runs a coroutine to completion on the Drogon loop (test_main owns a loop
// thread) and returns/throws its result.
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

template <typename F>
std::string gatewayErrorCodeOf(F&& f) {
    try {
        f();
    } catch (const GatewayError& e) {
        return e.code();
    }
    return "";
}

// Singleton registry is shared across tests in this binary: disable
// everything registered so far, then each test enables only its own rails.
void resetRegistry() {
    auto& registry = GatewayRegistry::instance();
    for (const auto& adapter : registry.all()) {
        registry.enable(adapter->config().id, false);
    }
}

GatewayConfig baseCfg(const std::string& id, const std::string& type, int fee_bps) {
    GatewayConfig cfg;
    cfg.id = id;
    cfg.type = type;
    cfg.name = id;
    cfg.credential_ref = "gateway.test." + id;
    cfg.currency = "GHS";
    cfg.fee_bps = fee_bps;
    cfg.enabled = true;
    return cfg;
}

std::shared_ptr<GatewayAdapter> registerConfigured(const GatewayConfig& cfg) {
    auto adapter = GatewayRegistry::createAdapter(cfg);
    if (!adapter) throw std::runtime_error("test helper: unknown gateway type");
    adapter->configure(cfg);
    GatewayRegistry::instance().registerAdapter(adapter);
    return adapter;
}

}  // namespace

DROGON_TEST(GatewayFactoryTest) {
    const char* types[] = {"paystack", "flutterwave", "hubtel", "mtn_momo", "mock"};
    for (const char* type : types) {
        auto cfg = baseCfg(std::string("t_factory_") + type, type, 0);
        auto adapter = GatewayRegistry::createAdapter(cfg);
        REQUIRE(adapter != nullptr);
        adapter->configure(cfg);
        CHECK(adapter->config().id == cfg.id);
    }
    CHECK(GatewayRegistry::createAdapter(baseCfg("t_factory_x", "nope", 0)) == nullptr);
}

DROGON_TEST(GatewayConfigFromJsonTest) {
    Json::Value obj;
    obj["id"] = "paystack";
    obj["type"] = "paystack";
    obj["base_url"] = "https://api.paystack.co";
    obj["credential_ref"] = "gateway.paystack";
    obj["currency"] = "GHS";
    obj["enabled"] = true;
    obj["timeout_ms"] = 15000;
    obj["capabilities"] = Json::arrayValue;
    obj["capabilities"].append("collect");
    obj["capabilities"].append("payout_wallet");
    obj["fee_schedule"] = Json::Value(Json::objectValue);
    obj["fee_schedule"]["fee_bps"] = 180;
    obj["limits"] = Json::Value(Json::objectValue);
    obj["limits"]["max_amount_minor"] = 500000;
    const auto cfg = GatewayRegistry::configFromJson(obj);
    CHECK(cfg.fee_bps == 180);
    CHECK(cfg.max_amount_minor == 500000);
    CHECK(cfg.timeout_ms == 15000);
    REQUIRE(cfg.capabilities.size() == 2);
    CHECK(hasCapability(cfg.capabilities, GatewayCapability::Collect));
    CHECK(hasCapability(cfg.capabilities, GatewayCapability::PayoutToWallet));
}

DROGON_TEST(GatewayRouterRankingTest) {
    resetRegistry();
    auto& registry = GatewayRegistry::instance();
    GatewayRouter router(registry);

    auto mtn_cfg = baseCfg("t_mtn", "mtn_momo", 150);
    mtn_cfg.capabilities = {GatewayCapability::Collect, GatewayCapability::Webhook};
    registerConfigured(mtn_cfg);

    auto ps_cfg = baseCfg("t_paystack", "paystack", 180);
    ps_cfg.capabilities = {GatewayCapability::Collect,
                           GatewayCapability::PayoutToWallet};
    registerConfigured(ps_cfg);

    auto mock_cfg = baseCfg("t_mock", "mock", 100);
    mock_cfg.capabilities = {GatewayCapability::Collect};
    registerConfigured(mock_cfg);

    RouteRequest route;
    route.capability = GatewayCapability::Collect;
    route.direction = Direction::In;
    route.currency = "GHS";
    route.amount_minor = 5000;

    const auto ranked = router.rank(route);
    REQUIRE(ranked.size() == 3);
    CHECK(ranked[0]->config().id == "t_mock");      // cheapest first
    CHECK(ranked[1]->config().id == "t_mtn");
    CHECK(ranked[2]->config().id == "t_paystack");

    // Merchant preference wins over fee.
    route.preferred_gateway = "t_paystack";
    CHECK(router.rank(route)[0]->config().id == "t_paystack");
    route.preferred_gateway.clear();

    // Disabled rails are excluded.
    registry.enable("t_mock", false);
    CHECK(router.rank(route).size() == 2);
    registry.enable("t_mock", true);

    // Amount limits are honoured.
    auto limited_ps = baseCfg("t_paystack", "paystack", 180);
    limited_ps.capabilities = {GatewayCapability::Collect,
                               GatewayCapability::PayoutToWallet};
    limited_ps.max_amount_minor = 1000;
    auto limited_adapter = registry.get("t_paystack");
    REQUIRE(limited_adapter != nullptr);
    limited_adapter->configure(limited_ps);
    CHECK(router.rank(route).size() == 2);  // paystack excluded at 5000
    limited_adapter->configure(ps_cfg);
    CHECK(router.rank(route).size() == 3);

    // Three consecutive failures mark a rail down; router excludes it.
    for (int i = 0; i < 3; ++i) registry.recordOutcome("t_mtn", false, "boom");
    CHECK(registry.healthOf("t_mtn").status == "down");
    std::vector<std::string> ids;
    for (const auto& a : router.rank(route)) ids.push_back(a->config().id);
    CHECK(std::find(ids.begin(), ids.end(), "t_mtn") == ids.end());

    registry.enable("t_mtn", false);
    registry.enable("t_paystack", false);
    registry.enable("t_mock", false);
}

DROGON_TEST(GatewayRouterFallbackTest) {
    resetRegistry();
    auto& registry = GatewayRegistry::instance();
    GatewayRouter router(registry);

    auto cfg_a = baseCfg("t2_mock_a", "mock", 100);
    cfg_a.capabilities = {GatewayCapability::Collect};
    cfg_a.account_id = "fail_transient";  // mock knob: always fail transiently
    registerConfigured(cfg_a);
    auto cfg_b = baseCfg("t2_mock_b", "mock", 200);
    cfg_b.capabilities = {GatewayCapability::Collect};
    registerConfigured(cfg_b);

    InflowRequest req;
    req.merchant_id = "m-1";
    req.customer_ref = "0244123456";
    req.idempotency_key = "fail-init-1";  // mock inflow fails transiently on this
    req.amount_minor = 5000;
    const auto result = waitFor(router.executeInflow(req));
    CHECK(result.external_ref.rfind("t2_mock_b:", 0) == 0);
    CHECK(registry.healthOf("t2_mock_a").failures >= 1);
    CHECK(registry.healthOf("t2_mock_b").successes >= 1);

    registry.enable("t2_mock_a", false);
    registry.enable("t2_mock_b", false);
}

DROGON_TEST(PaystackWebhookTest) {
    setenv("MAGMAPAY_SECRET_GATEWAY_PAYSTACK", "sk_test_secret", 1);
    GatewayConfig cfg;
    cfg.id = "t_ps";
    cfg.type = "paystack";
    cfg.credential_ref = "gateway.paystack";
    PaystackAdapter adapter;
    adapter.configure(cfg);

    const std::string body =
        R"({"event":"charge.success","data":{"reference":"ref-123","status":"success"}})";
    const std::string sig =
        "47ee4e70234cddf2c69f5cc47cc4bfc1c05b4c2b1ddb2d007c0b62647a87d4e2"
        "f38350788d67d402d366d5a410406e626885757ab152f4538290db9c86752e16";
    WebhookPayload payload;
    payload.raw_body = body;
    payload.signature_header = sig;
    CHECK(adapter.verifyWebhook(payload));

    payload.signature_header = "deadbeef";
    CHECK(!adapter.verifyWebhook(payload));

    const auto parsed = adapter.parseWebhook(body, sig);
    CHECK(parsed.canonical_event == "payment.succeeded");
    CHECK(parsed.status_hint == CanonicalStatus::Success);
    CHECK(parsed.external_ref == "ref-123");

    CHECK(PaystackAdapter::mapStatus("abandoned") == CanonicalStatus::Expired);
    CHECK(PaystackAdapter::mapStatus("processing") == CanonicalStatus::Pending);

    // Missing secret fails closed.
    GatewayConfig bare;
    bare.id = "t_ps_bare";
    bare.type = "paystack";
    bare.credential_ref = "gateway.paystack_unset_xyz";
    PaystackAdapter bare_adapter;
    bare_adapter.configure(bare);
    WebhookPayload p2;
    p2.raw_body = body;
    p2.signature_header = sig;
    CHECK(!bare_adapter.verifyWebhook(p2));
}

DROGON_TEST(FlutterwaveWebhookTest) {
    setenv("MAGMAPAY_SECRET_GATEWAY_FLUTTERWAVE", "FLWSECK_TEST-secret", 1);
    GatewayConfig cfg;
    cfg.id = "t_fw";
    cfg.type = "flutterwave";
    cfg.credential_ref = "gateway.flutterwave";
    FlutterwaveAdapter adapter;
    adapter.configure(cfg);

    const std::string body =
        R"({"event":"charge.completed","data":{"status":"successful","tx_ref":"tx-9","id":12345}})";
    const std::string sig =
        "1cfc23e8f1aca2f0553b7dbdda906f78546459f0f942f495c7770615e8df09da";
    WebhookPayload payload;
    payload.raw_body = body;
    payload.signature_header = sig;
    CHECK(adapter.verifyWebhook(payload));

    // Legacy verif-hash (secret itself) also accepted.
    payload.signature_header = "FLWSECK_TEST-secret";
    CHECK(adapter.verifyWebhook(payload));
    payload.signature_header = "wrong";
    CHECK(!adapter.verifyWebhook(payload));

    const auto parsed = adapter.parseWebhook(body, sig);
    CHECK(parsed.canonical_event == "payment.succeeded");
    CHECK(parsed.status_hint == CanonicalStatus::Success);
    CHECK(parsed.external_ref == "tx-9");

    // Explicit failed status overrides the ambiguous charge.completed event.
    const auto failed = adapter.parseWebhook(
        R"({"event":"charge.completed","data":{"status":"failed","tx_ref":"tx-10"}})",
        sig);
    CHECK(failed.status_hint == CanonicalStatus::Failed);
}

DROGON_TEST(MtnAdapterTest) {
    setenv("MAGMAPAY_SECRET_GATEWAY_MTN_COLLECTION_CALLBACK_SECRET", "cbsecret", 1);
    GatewayConfig cfg;
    cfg.id = "mtn_momo";
    cfg.type = "mtn_momo";
    cfg.credential_ref = "gateway.mtn.collection";
    cfg.account_id = "mtn-ghana";
    MtnMoMoAdapter adapter;
    adapter.configure(cfg);

    WebhookPayload payload;
    payload.raw_body =
        R"({"status":"SUCCESSFUL","externalId":"order-9","amount":"10.50","currency":"GHS"})";
    payload.signature_header = "cbsecret";
    CHECK(adapter.verifyWebhook(payload));
    payload.signature_header = "nope";
    CHECK(!adapter.verifyWebhook(payload));

    const auto parsed = adapter.parseWebhook(payload.raw_body, "cbsecret");
    CHECK(parsed.canonical_event == "payment.succeeded");
    CHECK(parsed.status_hint == CanonicalStatus::Success);
    CHECK(parsed.external_ref == "order-9");
    CHECK(MtnMoMoAdapter::mapStatus("PENDING") == CanonicalStatus::Pending);

    const std::string ref = MtnMoMoAdapter::newReferenceId();
    REQUIRE(ref.size() == 36);
    CHECK(ref[8] == '-');
    CHECK(ref[13] == '-');
    CHECK(ref[18] == '-');
    CHECK(ref[23] == '-');
    CHECK(ref[14] == '4');
    CHECK(std::string("89ab").find(ref[19]) != std::string::npos);

    // Collection-only adapter: payout is an explicit unsupported operation.
    PayoutRequest payout;
    payout.amount_minor = 100;
    const std::string code =
        gatewayErrorCodeOf([&] { (void)waitFor(adapter.initiatePayout(payout)); });
    CHECK(code == "unsupported_operation");
}

DROGON_TEST(HubtelHelpersTest) {
    CHECK(HubtelAdapter::basicAuthFor("cid", "csecret") ==
          "Basic Y2lkOmNzZWNyZXQ=");
    CHECK(HubtelAdapter::channelForMsisdn("0244123456") == "mtn");
    CHECK(HubtelAdapter::channelForMsisdn("+233204123456") == "vodafone");
    CHECK(HubtelAdapter::channelForMsisdn("0271234567") == "airteltigo");
    CHECK(HubtelAdapter::channelForMsisdn("999").empty());

    GatewayConfig cfg;
    cfg.id = "t_hub";
    cfg.type = "hubtel";
    cfg.credential_ref = "gateway.hubtel";
    cfg.account_id = "201234";
    HubtelAdapter adapter;
    adapter.configure(cfg);
    bool probe = waitFor(adapter.probeHealth());
    CHECK(!probe);  // no env secrets in this test process yet
    setenv("MAGMAPAY_SECRET_GATEWAY_HUBTEL_CLIENT_ID", "cid", 1);
    setenv("MAGMAPAY_SECRET_GATEWAY_HUBTEL_CLIENT_SECRET", "csecret", 1);
    adapter.configure(cfg);
    probe = waitFor(adapter.probeHealth());
    CHECK(probe);

    const auto parsed = adapter.parseWebhook(
        R"({"ResponseCode":"0000","Data":{"TransactionId":"ht-1","Status":"Success","ClientReference":"order-5"}})",
        "");
    CHECK(parsed.status_hint == CanonicalStatus::Success);
    CHECK(parsed.external_ref == "ht-1");
}

DROGON_TEST(MockGatewayTest) {
    GatewayConfig cfg;
    cfg.id = "t_mock_op";
    cfg.type = "mock";
    MockGatewayAdapter adapter;
    adapter.configure(cfg);

    InflowRequest req;
    req.idempotency_key = "key1";
    req.amount_minor = 2500;
    const auto inflow = waitFor(adapter.initiateInflow(req));
    CHECK(inflow.external_ref == "t_mock_op:key1");
    CHECK(inflow.instruction.rfind("mock://checkout/", 0) == 0);

    const auto ok = waitFor(adapter.checkStatus("t_mock_op:key1"));
    CHECK(ok.status == CanonicalStatus::Success);
    const auto bad = waitFor(adapter.checkStatus("t_mock_op:fail-1"));
    CHECK(bad.status == CanonicalStatus::Failed);

    WebhookPayload payload;
    payload.raw_body = R"({"event":"payment.succeeded","reference":"r1","status":"success"})";
    payload.signature_header = "mock_ok";
    CHECK(adapter.verifyWebhook(payload));
    const auto parsed = adapter.parseWebhook(payload.raw_body, "mock_ok");
    CHECK(parsed.canonical_event == "payment.succeeded");
    CHECK(parsed.external_ref == "r1");
    CHECK(parsed.status_hint == CanonicalStatus::Success);
}

DROGON_TEST(GatewaySnapshotHidesSecretsTest) {
    resetRegistry();
    setenv("MAGMAPAY_SECRET_GATEWAY_TEST_SNAP", "super-secret-value", 1);
    auto cfg = baseCfg("t_snap", "paystack", 100);
    cfg.credential_ref = "gateway.test.snap";
    registerConfigured(cfg);
    const std::string snapshot =
        GatewayRegistry::instance().snapshotJson().toStyledString();
    CHECK(snapshot.find("super-secret-value") == std::string::npos);
    CHECK(snapshot.find("t_snap") != std::string::npos);
    GatewayRegistry::instance().enable("t_snap", false);
}
