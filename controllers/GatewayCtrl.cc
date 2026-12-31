#include "GatewayCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../gateways/GatewayTypes.h"
#include "../gateways/registry/GatewayRegistry.h"
#include <drogon/drogon.h>

namespace magmapay {
namespace {

// Merchant-safe rail view (Phase 5 dashboard, FR-9.1): enabled rails only,
// and only the fields a merchant needs to pick a rail — never base URLs,
// credential references, fees or limits (platform-operator detail).
Json::Value merchantRailJson(const gateway::GatewayAdapter& adapter) {
    const auto& cfg = adapter.config();
    Json::Value item;
    item["id"] = cfg.id;
    item["type"] = cfg.type;
    item["name"] = cfg.name;
    item["currency"] = cfg.currency;
    Json::Value caps(Json::arrayValue);
    for (const auto cap : cfg.capabilities) {
        caps.append(gateway::capabilityName(cap));
    }
    item["capabilities"] = caps;
    item["health"] =
        gateway::GatewayRegistry::instance().healthOf(cfg.id).status;
    return item;
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> GatewayCtrl::list(drogon::HttpRequestPtr req) {
    try {
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        if (ctx.isMerchant()) {
            Json::Value out(Json::arrayValue);
            for (const auto& adapter :
                 gateway::GatewayRegistry::instance().all()) {
                if (!adapter->config().enabled) continue;
                out.append(merchantRailJson(*adapter));
            }
            co_return api::successResponse(out);
        }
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
        const auto ctx = auth::identityFromRequest(req);
        if (ctx.subjectId.empty()) {
            throw ApiError::unauthorized("unauthorized",
                                         "Authentication required");
        }
        if (ctx.isMerchant()) {
            auto adapter = gateway::GatewayRegistry::instance().get(gatewayId);
            if (!adapter || !adapter->config().enabled) {
                throw ApiError::notFound("gateway_not_found",
                                         "Gateway not found");
            }
            co_return api::successResponse(merchantRailJson(*adapter));
        }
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
