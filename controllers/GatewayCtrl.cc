#include "GatewayCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../gateways/registry/GatewayRegistry.h"
#include <drogon/drogon.h>

namespace magmapay {

drogon::Task<drogon::HttpResponsePtr> GatewayCtrl::list(drogon::HttpRequestPtr req) {
    try {
        if (auto err = auth::requireRoles(
                req, {"super_admin", "operator", "finance_admin"})) {
            co_return *err;
        }
        co_return api::successResponse(
            gateway::GatewayRegistry::instance().snapshotJson());
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "GatewayCtrl::list failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "gateway_unavailable", "Gateway registry unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> GatewayCtrl::get(drogon::HttpRequestPtr req,
                                                       std::string gatewayId) {
    try {
        if (auto err = auth::requireRoles(
                req, {"super_admin", "operator", "finance_admin"})) {
            co_return *err;
        }
        const auto snapshot = gateway::GatewayRegistry::instance().snapshotJson();
        for (const auto& item : snapshot) {
            if (item.isObject() && item.isMember("id") && item["id"].isString() &&
                item["id"].asString() == gatewayId) {
                co_return api::successResponse(item);
            }
        }
        throw ApiError::notFound("gateway_not_found", "Gateway not found");
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "GatewayCtrl::get failed: " << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "gateway_unavailable", "Gateway registry unavailable"));
    }
}

}  // namespace magmapay
