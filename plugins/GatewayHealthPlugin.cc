#include "GatewayHealthPlugin.h"
#include "../gateways/registry/GatewayRegistry.h"
#include <drogon/drogon.h>

namespace magmapay {

void GatewayHealthPlugin::initAndStart(const Json::Value& config) {
    double interval = 60.0;
    if (config.isObject() && config.isMember("interval_seconds") &&
        config["interval_seconds"].isNumeric()) {
        interval = config["interval_seconds"].asDouble();
        if (interval < 5.0) interval = 5.0;
    }
    sweep();  // populate health immediately at startup
    timer_ = drogon::app().getLoop()->runEvery(interval, [this]() { sweep(); });
    started_ = true;
    LOG_INFO << "GatewayHealthPlugin: probing gateways every " << interval << "s";
}

void GatewayHealthPlugin::shutdown() {
    if (started_) {
        drogon::app().getLoop()->invalidateTimer(timer_);
        started_ = false;
    }
}

void GatewayHealthPlugin::sweep() {
    auto& registry = gateway::GatewayRegistry::instance();
    for (const auto& adapter : registry.all()) {
        const std::string id = adapter->config().id;
        if (registry.healthOf(id).status == "disabled") continue;
        drogon::async_run([adapter]() -> drogon::Task<void> {
            bool ok = false;
            std::string error;
            try {
                ok = co_await adapter->probeHealth();
                if (!ok) error = "probe failed";
            } catch (const std::exception& e) {
                error = e.what();
            }
            try {
                gateway::GatewayRegistry::instance().recordOutcome(
                    adapter->config().id, ok, error);
            } catch (const std::exception& e) {
                LOG_ERROR << "Health sweep recordOutcome failed: " << e.what();
            }
        });
    }
}

}  // namespace magmapay
