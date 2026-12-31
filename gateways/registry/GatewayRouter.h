#pragma once

#include "GatewayRegistry.h"
#include <drogon/utils/coroutine.h>
#include <memory>
#include <string>
#include <vector>

namespace magmapay::gateway {

// Routing policy input (FR-1.5): capability + direction + currency + amount
// limits, optional merchant-preferred gateway id.
struct RouteRequest {
    GatewayCapability capability = GatewayCapability::Collect;
    Direction direction = Direction::In;
    std::string currency;                 // "" = any
    int64_t amount_minor = 0;             // 0 = skip limit filter
    std::string preferred_gateway;        // "" = none
};

// ---------------------------------------------------------------------------
// Gateway router (Phase 2, FR-1.5/1.6): ranked candidate selection with
// ordered fallback. Ranking: preferred gateway first, then health
// (up < unknown < degraded; down/disabled excluded), then fee_bps ascending,
// then id for determinism. Execution tries adapters in rank order; only
// retryable GatewayErrors fall through to the next candidate.
// ---------------------------------------------------------------------------
class GatewayRouter {
public:
    explicit GatewayRouter(GatewayRegistry& registry) : registry_(registry) {}

    std::vector<std::shared_ptr<GatewayAdapter>> rank(const RouteRequest& req) const;

    drogon::Task<InflowResult> executeInflow(
        const InflowRequest& req, const std::string& preferred_gateway = "");
    drogon::Task<PayoutResult> executePayout(
        const PayoutRequest& req, GatewayCapability capability,
        const std::string& preferred_gateway = "");
    drogon::Task<StatusResult> executeStatusCheck(const std::string& gateway_id,
                                                  const std::string& external_ref);

private:
    GatewayRegistry& registry_;
};

// Convenience accessor for the process-wide registry.
inline GatewayRouter& defaultRouter() {
    static GatewayRouter router(GatewayRegistry::instance());
    return router;
}

}  // namespace magmapay::gateway
