#pragma once

#include "GatewayAdapter.h"
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace magmapay::gateway {

// ---------------------------------------------------------------------------
// Config-driven registry of active gateways (FR-1.1, FR-1.3).
// Adapters are instantiated from the `gateway` DB table (+ optional YAML
// overrides). Credentials are referenced, never embedded.
// ---------------------------------------------------------------------------
class GatewayRegistry {
public:
    static GatewayRegistry& instance();

    // Load all enabled gateways from a JSON config blob (DB-backed in Phase 2).
    void loadFromConfig(const std::string& json_config);

    void registerAdapter(std::shared_ptr<GatewayAdapter> adapter);
    void enable(const std::string& id, bool on);

    std::shared_ptr<GatewayAdapter> get(const std::string& id) const;
    std::vector<std::shared_ptr<GatewayAdapter>> all() const;

    // Used by the router (FR-1.5) to pick capable, enabled rails.
    std::vector<std::shared_ptr<GatewayAdapter>> capableOf(
        GatewayCapability cap, Direction dir = Direction::Both) const;

private:
    GatewayRegistry() = default;
    mutable std::shared_mutex mtx_;
    std::unordered_map<std::string, std::shared_ptr<GatewayAdapter>> adapters_;
    std::unordered_map<std::string, bool> enabled_;
};

}  // namespace magmapay::gateway
