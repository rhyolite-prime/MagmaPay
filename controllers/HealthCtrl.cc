#include "HealthCtrl.h"
#include <drogon/drogon.h>

namespace magmapay {

Json::Value HealthCtrl::baseHealthJson() {
    Json::Value body;
    body["status"] = "ok";
    body["service"] = "MagmaPay";
    std::string version = "0.1.0";
    try {
        const auto cfg = drogon::app().getCustomConfig();
        if (cfg.isObject() && cfg.isMember("service")) {
            const auto& svc = cfg["service"];
            if (svc.isMember("version") && svc["version"].isString()) {
                version = svc["version"].asString();
            }
        }
    } catch (const std::exception&) {
        // Custom config not loaded (e.g. unit tests) — keep the default.
    }
    body["version"] = version;
    return body;
}

namespace {
drogon::HttpResponsePtr jsonResp(Json::Value body,
                                 drogon::HttpStatusCode status = drogon::k200OK) {
    auto resp = drogon::HttpResponse::newHttpJsonResponse(std::move(body));
    resp->setStatusCode(status);
    return resp;
}
}  // namespace

drogon::Task<drogon::HttpResponsePtr> HealthCtrl::health(
    drogon::HttpRequestPtr /*req*/) {
    co_return jsonResp(baseHealthJson());
}

drogon::Task<drogon::HttpResponsePtr> HealthCtrl::ready(
    drogon::HttpRequestPtr /*req*/) {
    auto body = baseHealthJson();
    auto db = drogon::app().getDbClient();
    if (!db) {
        body["status"] = "not_ready";
        body["checks"]["database"] = "not_configured";
        co_return jsonResp(body, drogon::k503ServiceUnavailable);
    }
    try {
        co_await db->execSqlCoro("SELECT 1");
        body["checks"]["database"] = "up";
        // Redis is configured in config.json and connected by Drogon at
        // startup; a live ping is added with the Phase 1 cache usage.
        body["checks"]["redis"] = "configured";
        co_return jsonResp(body);
    } catch (const std::exception& e) {
        LOG_ERROR << "readiness database check failed: " << e.what();
        body["status"] = "not_ready";
        body["checks"]["database"] = "down";
        co_return jsonResp(body, drogon::k503ServiceUnavailable);
    }
}

}  // namespace magmapay
