#include "GatewayRegistry.h"
#include "../flutterwave/FlutterwaveAdapter.h"
#include "../hubtel/HubtelAdapter.h"
#include "../mock/MockGatewayAdapter.h"
#include "../mtn/MtnMoMoAdapter.h"
#include "../paystack/PaystackAdapter.h"
#include "../airteltigo/AirtelTigoAdapter.h"
#include "../card/CardPspAdapter.h"
#include "../ghipss/GhipssAdapter.h"
#include "../vodafone/VodafoneAdapter.h"
#include <drogon/drogon.h>
#include <algorithm>
#include <chrono>

namespace magmapay::gateway {
namespace {

bool jsonBool(const Json::Value& obj, const char* key, bool fallback) {
    return obj.isMember(key) && obj[key].isBool() ? obj[key].asBool() : fallback;
}

std::string jsonStr(const Json::Value& obj, const char* key) {
    return obj.isMember(key) && obj[key].isString() ? obj[key].asString()
                                                    : std::string{};
}

int64_t jsonInt(const Json::Value& obj, const char* key, int64_t fallback) {
    if (obj.isMember(key) && obj[key].isNumeric()) return obj[key].asInt64();
    return fallback;
}

bool parseJsonText(const std::string& text, Json::Value& out) {
    Json::CharReaderBuilder builder;
    const std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    return reader->parse(text.data(), text.data() + text.size(), &out, nullptr);
}

}  // namespace

GatewayRegistry& GatewayRegistry::instance() {
    static GatewayRegistry inst;
    return inst;
}

std::shared_ptr<GatewayAdapter> GatewayRegistry::createAdapter(
    const GatewayConfig& cfg) {
    if (cfg.type == "paystack") return std::make_shared<PaystackAdapter>();
    if (cfg.type == "flutterwave") return std::make_shared<FlutterwaveAdapter>();
    if (cfg.type == "hubtel") return std::make_shared<HubtelAdapter>();
    if (cfg.type == "mtn_momo" || cfg.type == "mtn")
        return std::make_shared<MtnMoMoAdapter>();
    if (cfg.type == "mock") return std::make_shared<MockGatewayAdapter>();
    if (cfg.type == "vodafone") return std::make_shared<VodafoneAdapter>();
    if (cfg.type == "airteltigo") return std::make_shared<AirtelTigoAdapter>();
    if (cfg.type == "ghipss") return std::make_shared<GhipssAdapter>();
    if (cfg.type == "card") return std::make_shared<CardPspAdapter>();
    return nullptr;
}

GatewayConfig GatewayRegistry::configFromJson(const Json::Value& obj) {
    GatewayConfig cfg;
    cfg.id = jsonStr(obj, "id");
    cfg.type = jsonStr(obj, "type");
    cfg.name = jsonStr(obj, "name");
    cfg.base_url = jsonStr(obj, "base_url");
    cfg.credential_ref = jsonStr(obj, "credential_ref");
    cfg.currency = jsonStr(obj, "currency");
    if (cfg.currency.empty()) cfg.currency = "GHS";
    cfg.directions = parseDirection(jsonStr(obj, "directions")).value_or(Direction::Both);
    cfg.timeout_ms = static_cast<int>(jsonInt(obj, "timeout_ms", cfg.timeout_ms));
    if (cfg.timeout_ms <= 0) cfg.timeout_ms = 30000;
    cfg.enabled = jsonBool(obj, "enabled", true);
    cfg.fee_bps = static_cast<int>(jsonInt(obj, "fee_bps", 0));
    cfg.min_amount_minor = jsonInt(obj, "min_amount_minor", 0);
    cfg.max_amount_minor = jsonInt(obj, "max_amount_minor", 0);
    cfg.account_id = jsonStr(obj, "account_id");

    if (obj.isMember("capabilities") && obj["capabilities"].isArray()) {
        for (const auto& item : obj["capabilities"]) {
            if (item.isString()) {
                if (auto cap = parseCapability(item.asString())) {
                    cfg.capabilities.push_back(*cap);
                }
            }
        }
    }
    // DB shape: fee_bps inside fee_schedule, limits inside limits object.
    if (obj.isMember("fee_schedule") && obj["fee_schedule"].isObject()) {
        cfg.fee_bps = static_cast<int>(
            jsonInt(obj["fee_schedule"], "fee_bps", cfg.fee_bps));
    }
    if (obj.isMember("limits") && obj["limits"].isObject()) {
        cfg.min_amount_minor =
            jsonInt(obj["limits"], "min_amount_minor", cfg.min_amount_minor);
        cfg.max_amount_minor =
            jsonInt(obj["limits"], "max_amount_minor", cfg.max_amount_minor);
    }
    return cfg;
}

void GatewayRegistry::registerAdapter(std::shared_ptr<GatewayAdapter> a) {
    if (!a) return;
    const std::string id = a->config().id;
    {
        std::unique_lock lock(mtx_);
        adapters_[id] = a;
        enabled_[id] = a->config().enabled;
    }
    std::lock_guard lock(health_mtx_);
    health_.try_emplace(id);
}

void GatewayRegistry::enable(const std::string& id, bool on) {
    std::unique_lock lock(mtx_);
    enabled_[id] = on;
}

std::shared_ptr<GatewayAdapter> GatewayRegistry::get(const std::string& id) const {
    std::shared_lock lock(mtx_);
    auto it = adapters_.find(id);
    return it == adapters_.end() ? nullptr : it->second;
}

std::vector<std::shared_ptr<GatewayAdapter>> GatewayRegistry::all() const {
    std::shared_lock lock(mtx_);
    std::vector<std::shared_ptr<GatewayAdapter>> out;
    for (auto& kv : adapters_) out.push_back(kv.second);
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a->config().id < b->config().id;
    });
    return out;
}

std::vector<std::shared_ptr<GatewayAdapter>> GatewayRegistry::capableOf(
    GatewayCapability cap, Direction dir) const {
    std::shared_lock lock(mtx_);
    std::vector<std::shared_ptr<GatewayAdapter>> out;
    for (auto& kv : adapters_) {
        const auto& c = kv.second->config();
        auto en = enabled_.find(c.id);
        if (en != enabled_.end() && !en->second) continue;
        if (dir != Direction::Both && c.directions != Direction::Both &&
            c.directions != dir)
            continue;
        if (hasCapability(c.capabilities, cap)) out.push_back(kv.second);
    }
    return out;
}

void GatewayRegistry::loadFromConfig(const std::string& json_config) {
    Json::Value root;
    if (!parseJsonText(json_config, root) || !root.isArray()) {
        LOG_WARN << "GatewayRegistry::loadFromConfig: expected a JSON array";
        return;
    }
    for (const auto& item : root) {
        if (!item.isObject()) continue;
        GatewayConfig cfg = configFromJson(item);
        auto adapter = createAdapter(cfg);
        if (!adapter) {
            LOG_WARN << "GatewayRegistry: unknown gateway type '" << cfg.type
                     << "' for id '" << cfg.id << "' — skipped";
            continue;
        }
        adapter->configure(cfg);
        registerAdapter(adapter);
    }
}

drogon::Task<bool> GatewayRegistry::loadFromDatabase() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        LOG_WARN << "GatewayRegistry: no DB client yet — gateway table not "
                    "loaded (startup retry / hourly reload will pick it up)";
        co_return false;
    }
    try {
        const auto rows = co_await db->execSqlCoro(
            "SELECT id, type, name, base_url, credential_ref, currency,"
            " capabilities::text AS capabilities,"
            " fee_schedule::text AS fee_schedule,"
            " limits::text AS limits, timeout_ms, enabled, health_status,"
            " account_id FROM gateway ORDER BY id");
        // Build the replacement set locally, then swap atomically so
        // in-flight requests keep working on the previous adapters and
        // rows deleted/disabled in the DB disappear on reload.
        std::unordered_map<std::string, std::shared_ptr<GatewayAdapter>> fresh;
        std::unordered_map<std::string, bool> freshEnabled;
        std::unordered_map<std::string, std::string> freshStoredHealth;
        int loaded = 0;
        for (const auto& row : rows) {
            Json::Value obj;
            auto str = [&](const char* col) {
                const auto& f = row[col];
                return f.isNull() ? std::string{} : f.as<std::string>();
            };
            obj["id"] = str("id");
            obj["type"] = str("type");
            obj["name"] = str("name");
            obj["base_url"] = str("base_url");
            obj["credential_ref"] = str("credential_ref");
            obj["currency"] = str("currency");
            obj["timeout_ms"] = row["timeout_ms"].isNull()
                                    ? 30000
                                    : row["timeout_ms"].as<int>();
            obj["enabled"] = row["enabled"].isNull() ? false
                                                     : row["enabled"].as<bool>();
            obj["account_id"] = str("account_id");
            Json::Value caps, fees, limits;
            if (parseJsonText(str("capabilities"), caps)) obj["capabilities"] = caps;
            if (parseJsonText(str("fee_schedule"), fees)) obj["fee_schedule"] = fees;
            if (parseJsonText(str("limits"), limits)) obj["limits"] = limits;

            GatewayConfig cfg = configFromJson(obj);
            auto adapter = createAdapter(cfg);
            if (!adapter) {
                LOG_WARN << "GatewayRegistry: unknown gateway type '" << cfg.type
                         << "' for id '" << cfg.id << "' — skipped";
                continue;
            }
            adapter->configure(cfg);
            fresh[cfg.id] = adapter;
            freshEnabled[cfg.id] = cfg.enabled;
            freshStoredHealth[cfg.id] = str("health_status");
            ++loaded;
        }
        {
            std::unique_lock lock(mtx_);
            adapters_ = std::move(fresh);
            enabled_ = std::move(freshEnabled);
        }
        {
            // Seed persisted health for newly-seen gateways; existing
            // entries keep their live counters/status across reloads.
            std::lock_guard lock(health_mtx_);
            for (const auto& [id, stored] : freshStoredHealth) {
                auto& entry = health_[id];
                if (entry.stored_status.empty())
                    entry.stored_status = stored.empty() ? "unknown" : stored;
            }
        }
        LOG_INFO << "GatewayRegistry: loaded " << loaded << " gateway(s) from DB";
        co_return true;
    } catch (const std::exception& e) {
        LOG_ERROR << "GatewayRegistry::loadFromDatabase failed: " << e.what();
        co_return false;
    }
}

void GatewayRegistry::recordOutcome(const std::string& id, bool success,
                                    const std::string& error) {
    const auto now_s = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    std::lock_guard lock(health_mtx_);
    auto& st = health_[id];
    st.last_outcome_epoch_s = now_s;
    if (success) {
        ++st.successes;
        st.consecutive_failures = 0;
        st.last_error.clear();
    } else {
        ++st.failures;
        ++st.consecutive_failures;
        st.last_error = error;
    }
}

GatewayHealthSnapshot GatewayRegistry::healthLocked(const std::string& id,
                                                    const HealthState& st,
                                                    bool enabled) const {
    (void)id;
    GatewayHealthSnapshot snap;
    snap.successes = st.successes;
    snap.failures = st.failures;
    snap.consecutive_failures = st.consecutive_failures;
    snap.last_error = st.last_error;
    snap.last_outcome_epoch_s = st.last_outcome_epoch_s;
    if (!enabled) {
        snap.status = "disabled";
    } else if (st.consecutive_failures >= 3) {
        snap.status = "down";
    } else if (st.failures > 0 && st.successes + st.failures >= 3 &&
               static_cast<double>(st.successes) /
                       (st.successes + st.failures) <
                   0.8) {
        snap.status = "degraded";
    } else if (st.successes > 0) {
        snap.status = "up";
    } else {
        snap.status = st.stored_status.empty() ? "unknown" : st.stored_status;
    }
    return snap;
}

GatewayHealthSnapshot GatewayRegistry::healthOf(const std::string& id) const {
    bool enabled = true;
    {
        std::shared_lock lock(mtx_);
        auto it = enabled_.find(id);
        if (it != enabled_.end()) enabled = it->second;
        if (adapters_.find(id) == adapters_.end()) {
            GatewayHealthSnapshot snap;
            snap.status = "unknown";
            return snap;
        }
    }
    std::lock_guard lock(health_mtx_);
    auto it = health_.find(id);
    if (it == health_.end()) {
        GatewayHealthSnapshot snap;
        snap.status = enabled ? "unknown" : "disabled";
        return snap;
    }
    return healthLocked(id, it->second, enabled);
}

Json::Value GatewayRegistry::snapshotJson() const {
    Json::Value out(Json::arrayValue);
    for (const auto& adapter : all()) {
        const auto& cfg = adapter->config();
        const auto health = healthOf(cfg.id);
        Json::Value item;
        item["id"] = cfg.id;
        item["type"] = cfg.type;
        item["name"] = cfg.name;
        item["baseUrl"] = cfg.base_url;
        item["currency"] = cfg.currency;
        item["directions"] = directionName(cfg.directions);
        item["enabled"] = health.status != "disabled";
        item["credentialRef"] = cfg.credential_ref;
        item["feeBps"] = cfg.fee_bps;
        item["minAmountMinor"] = cfg.min_amount_minor;
        item["maxAmountMinor"] = cfg.max_amount_minor;
        item["timeoutMs"] = cfg.timeout_ms;
        Json::Value caps(Json::arrayValue);
        for (auto c : cfg.capabilities) caps.append(capabilityName(c));
        item["capabilities"] = caps;
        Json::Value h;
        h["status"] = health.status;
        h["successes"] = health.successes;
        h["failures"] = health.failures;
        h["consecutiveFailures"] = health.consecutive_failures;
        h["lastOutcomeEpoch"] = health.last_outcome_epoch_s;
        if (!health.last_error.empty()) h["lastError"] = health.last_error;
        item["health"] = h;
        out.append(item);
    }
    return out;
}

}  // namespace magmapay::gateway
