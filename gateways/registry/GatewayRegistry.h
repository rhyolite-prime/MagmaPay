#pragma once

#include "GatewayAdapter.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace magmapay::gateway {

// Per-gateway outcome counters backing FR-1.7 health (in-memory; the DB
// `health_status` column is the persisted seed/restore point).
struct GatewayHealthSnapshot {
    std::string status = "unknown";  // unknown|up|down|degraded|disabled
    int successes = 0;
    int failures = 0;
    int consecutive_failures = 0;
    std::string last_error;
    int64_t last_outcome_epoch_s = 0;
};

// ---------------------------------------------------------------------------
// Config-driven registry of active gateways (FR-1.1, FR-1.3).
// Adapters are built by createAdapter() from `gateway` table rows
// (loadFromDatabase) or a JSON array (loadFromConfig, tests/dev overrides).
// Credentials are referenced, never embedded.
// ---------------------------------------------------------------------------
class GatewayRegistry {
public:
    static GatewayRegistry& instance();

    // Factory: config.type -> adapter instance (not yet configured).
    static std::shared_ptr<GatewayAdapter> createAdapter(const GatewayConfig& cfg);

    // Parse one config object (DB row shape or plain JSON) into GatewayConfig.
    static GatewayConfig configFromJson(const Json::Value& obj);

    // Load all rows from the `gateway` table, atomically replacing the
    // adapter set. Returns false (logged) when no DB client is configured
    // yet or the read failed — callers retry at startup and reload hourly
    // so enabling/disabling a gateway in the DB needs no restart. Unknown
    // types are skipped with a warning.
    drogon::Task<bool> loadFromDatabase();

    // Load from a JSON array string of config objects (dev/test overrides).
    void loadFromConfig(const std::string& json_config);

    void registerAdapter(std::shared_ptr<GatewayAdapter> adapter);
    void enable(const std::string& id, bool on);

    std::shared_ptr<GatewayAdapter> get(const std::string& id) const;
    std::vector<std::shared_ptr<GatewayAdapter>> all() const;

    // Used by the router (FR-1.5) to pick capable, enabled rails.
    std::vector<std::shared_ptr<GatewayAdapter>> capableOf(
        GatewayCapability cap, Direction dir = Direction::Both) const;

    // Health bookkeeping (FR-1.7): adapters/router record every outcome.
    void recordOutcome(const std::string& id, bool success,
                       const std::string& error = "");
    GatewayHealthSnapshot healthOf(const std::string& id) const;

    // Registry snapshot for admin endpoints (FR-1.6/1.7). Never includes
    // secrets or credential material — config references only.
    Json::Value snapshotJson() const;

private:
    GatewayRegistry() = default;

    struct HealthState {
        int successes = 0;
        int failures = 0;
        int consecutive_failures = 0;
        std::string last_error;
        int64_t last_outcome_epoch_s = 0;
        std::string stored_status = "unknown";  // last DB health_status
    };

    GatewayHealthSnapshot healthLocked(const std::string& id,
                                       const HealthState& st,
                                       bool enabled) const;

    mutable std::shared_mutex mtx_;
    std::unordered_map<std::string, std::shared_ptr<GatewayAdapter>> adapters_;
    std::unordered_map<std::string, bool> enabled_;
    mutable std::mutex health_mtx_;
    std::unordered_map<std::string, HealthState> health_;
};

}  // namespace magmapay::gateway
