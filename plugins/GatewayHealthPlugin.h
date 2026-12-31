#pragma once

#include <drogon/plugins/Plugin.h>
#include <trantor/net/EventLoop.h>

namespace magmapay {

// Gateway liveness sweeper (Phase 2, FR-1.7). Registered in config.json as
// "magmapay::GatewayHealthPlugin". Every `interval_seconds` (default 60) it
// probes each enabled adapter (GatewayAdapter::probeHealth — cheap for most
// rails, a cached-token check for MTN) and records the outcome in the
// registry health counters the router consults. Real operation outcomes are
// recorded by the router as they happen; probes keep idle rails honest.
class GatewayHealthPlugin : public drogon::Plugin<GatewayHealthPlugin> {
public:
    void initAndStart(const Json::Value& config) override;
    void shutdown() override;

private:
    void sweep();
    trantor::TimerId timer_;
    bool started_ = false;
};

}  // namespace magmapay
