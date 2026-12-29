#include "GatewayRegistry.h"
#include "../paystack/PaystackAdapter.h"
#include "../flutterwave/FlutterwaveAdapter.h"
#include "../hubtel/HubtelAdapter.h"
#include <json/json.h>

namespace magmapay::gateway {

GatewayRegistry& GatewayRegistry::instance() {
    static GatewayRegistry inst;
    return inst;
}

void GatewayRegistry::registerAdapter(std::shared_ptr<GatewayAdapter> a) {
    if (!a) return;
    std::unique_lock lock(mtx_);
    adapters_[a->config().id] = a;
    enabled_[a->config().id] = a->config().enabled;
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
    return out;
}

std::vector<std::shared_ptr<GatewayAdapter>> GatewayRegistry::capableOf(
    GatewayCapability cap, Direction /*dir*/) const {
    std::shared_lock lock(mtx_);
    std::vector<std::shared_ptr<GatewayAdapter>> out;
    for (auto& kv : adapters_) {
        const auto& c = kv.second->config();
        auto en = enabled_.find(c.id);
        if (en != enabled_.end() && !en->second) continue;
        for (auto x : c.capabilities) {
            if (x == cap) { out.push_back(kv.second); break; }
        }
    }
    return out;
}

void GatewayRegistry::loadFromConfig(const std::string& json_config) {
    // TODO (Phase 2): parse the `gateway` table rows; for each, construct the
    // correct adapter subclass by `type`, call configure(), registerAdapter().
    // Example wiring for the stubbed adapters already present in this folder:
    //   if (type == "paystack")    registerAdapter(std::make_shared<PaystackAdapter>());
    //   if (type == "flutterwave") registerAdapter(std::make_shared<FlutterwaveAdapter>());
    //   if (type == "hubtel")      registerAdapter(std::make_shared<HubtelAdapter>());
    (void)json_config;
}

}  // namespace magmapay::gateway
