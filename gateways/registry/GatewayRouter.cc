#include "GatewayRouter.h"
#include <algorithm>
#include <utility>

namespace magmapay::gateway {
namespace {

int healthRank(const std::string& status) {
    if (status == "up") return 0;
    if (status == "unknown") return 1;
    if (status == "degraded") return 2;
    return 3;  // down / disabled (filtered before ranking)
}

}  // namespace

std::vector<std::shared_ptr<GatewayAdapter>> GatewayRouter::rank(
    const RouteRequest& req) const {
    std::vector<std::shared_ptr<GatewayAdapter>> candidates =
        registry_.capableOf(req.capability, req.direction);
    std::vector<std::shared_ptr<GatewayAdapter>> filtered;
    for (const auto& adapter : candidates) {
        const auto& cfg = adapter->config();
        if (!req.currency.empty() && cfg.currency != req.currency) continue;
        if (req.amount_minor > 0) {
            if (cfg.min_amount_minor > 0 && req.amount_minor < cfg.min_amount_minor)
                continue;
            if (cfg.max_amount_minor > 0 && req.amount_minor > cfg.max_amount_minor)
                continue;
        }
        const std::string health = registry_.healthOf(cfg.id).status;
        if (health == "down" || health == "disabled") continue;
        filtered.push_back(adapter);
    }
    std::sort(filtered.begin(), filtered.end(),
              [&](const std::shared_ptr<GatewayAdapter>& a,
                  const std::shared_ptr<GatewayAdapter>& b) {
                  const auto& ca = a->config();
                  const auto& cb = b->config();
                  const bool pref_a = !req.preferred_gateway.empty() &&
                                      ca.id == req.preferred_gateway;
                  const bool pref_b = !req.preferred_gateway.empty() &&
                                      cb.id == req.preferred_gateway;
                  if (pref_a != pref_b) return pref_a;
                  const int ha = healthRank(registry_.healthOf(ca.id).status);
                  const int hb = healthRank(registry_.healthOf(cb.id).status);
                  if (ha != hb) return ha < hb;
                  if (ca.fee_bps != cb.fee_bps) return ca.fee_bps < cb.fee_bps;
                  return ca.id < cb.id;
              });
    return filtered;
}

drogon::Task<InflowResult> GatewayRouter::executeInflow(
    const InflowRequest& req, const std::string& preferred_gateway) {
    RouteRequest route;
    route.capability = GatewayCapability::Collect;
    route.direction = Direction::In;
    route.currency = req.currency;
    route.amount_minor = req.amount_minor;
    route.preferred_gateway = preferred_gateway;
    const auto candidates = rank(route);
    if (candidates.empty()) {
        throw GatewayError("no_route",
                           "no enabled gateway can collect " + req.currency +
                               " inflow",
                           false);
    }
    std::optional<GatewayError> last;
    for (const auto& adapter : candidates) {
        const std::string id = adapter->config().id;
        try {
            auto result = co_await adapter->initiateInflow(req);
            result.gateway_id = id;
            registry_.recordOutcome(id, true);
            co_return result;
        } catch (const GatewayError& e) {
            registry_.recordOutcome(id, false, e.what());
            if (!e.retryable()) throw;
            last = e;
        } catch (const std::exception& e) {
            registry_.recordOutcome(id, false, e.what());
            last = GatewayError("provider_unavailable", e.what(), true);
        }
    }
    throw last.value_or(GatewayError("no_route", "all gateways failed", false));
}

drogon::Task<PayoutResult> GatewayRouter::executePayout(
    const PayoutRequest& req, GatewayCapability capability,
    const std::string& preferred_gateway) {
    RouteRequest route;
    route.capability = capability;
    route.direction = Direction::Out;
    route.currency = req.currency;
    route.amount_minor = req.amount_minor;
    route.preferred_gateway = preferred_gateway;
    const auto candidates = rank(route);
    if (candidates.empty()) {
        throw GatewayError("no_route",
                           "no enabled gateway can pay out " + req.currency, false);
    }
    std::optional<GatewayError> last;
    for (const auto& adapter : candidates) {
        const std::string id = adapter->config().id;
        try {
            auto result = co_await adapter->initiatePayout(req);
            result.gateway_id = id;
            registry_.recordOutcome(id, true);
            co_return result;
        } catch (const GatewayError& e) {
            registry_.recordOutcome(id, false, e.what());
            if (!e.retryable()) throw;
            last = e;
        } catch (const std::exception& e) {
            registry_.recordOutcome(id, false, e.what());
            last = GatewayError("provider_unavailable", e.what(), true);
        }
    }
    throw last.value_or(GatewayError("no_route", "all gateways failed", false));
}

drogon::Task<StatusResult> GatewayRouter::executeStatusCheck(
    const std::string& gateway_id, const std::string& external_ref) {
    auto adapter = registry_.get(gateway_id);
    if (!adapter) {
        throw GatewayError("gateway_not_found", "unknown gateway: " + gateway_id,
                           false);
    }
    try {
        auto result = co_await adapter->checkStatus(external_ref);
        registry_.recordOutcome(gateway_id, true);
        co_return result;
    } catch (const GatewayError& e) {
        registry_.recordOutcome(gateway_id, false, e.what());
        throw;
    } catch (const std::exception& e) {
        registry_.recordOutcome(gateway_id, false, e.what());
        throw GatewayError("provider_unavailable", e.what(), true);
    }
}

}  // namespace magmapay::gateway
