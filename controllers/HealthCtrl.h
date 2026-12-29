#pragma once

#include <drogon/HttpController.h>
#include <json/json.h>

namespace magmapay {

// Liveness/readiness endpoints (Phase 0).
//   GET /healthz  -> process up (no dependency checks)
//   GET /readyz   -> PostgreSQL reachable (SELECT 1); 503 otherwise
class HealthCtrl : public drogon::HttpController<HealthCtrl> {
public:
    METHOD_LIST_BEGIN
    ADD_METHOD_TO(HealthCtrl::health, "/healthz", drogon::Get);
    ADD_METHOD_TO(HealthCtrl::ready, "/readyz", drogon::Get);
    METHOD_LIST_END

    drogon::Task<drogon::HttpResponsePtr> health(drogon::HttpRequestPtr req);
    drogon::Task<drogon::HttpResponsePtr> ready(drogon::HttpRequestPtr req);

    // Shared payload builder (also exercised by unit tests).
    static Json::Value baseHealthJson();
};

}  // namespace magmapay
