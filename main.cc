#include <drogon/drogon.h>
#include "core/auth/AuthService.h"
#include "gateways/registry/GatewayRegistry.h"
#include "core/payments/PaymentService.h"
#include "core/payments/PayoutService.h"
#include <filesystem>
#include <iostream>

int main() {
    // Load config from the working directory (repo root / container layout)
    // or from the parent directory (running out of build/).
    // config.json is canonical; config.docker.json is the compose variant
    // (service-name hosts) and is bind-mounted as config.json in containers.
    bool loaded = false;
    for (const char* path : {"config.json", "../config.json",
                             "config.docker.json", "../config.docker.json"}) {
        if (std::filesystem::exists(path)) {
            drogon::app().loadConfigFile(path);
            loaded = true;
            break;
        }
    }
    if (!loaded) {
        std::cerr << "Warning: no config file found; falling back to built-in "
                     "listener on 0.0.0.0:5555"
                  << std::endl;
        drogon::app().addListener("0.0.0.0", 5555);
    }
    // Hourly housekeeping: purge expired TOTP challenges/rate-limit windows
    // (Phase 1) and expire stale pending payments (Phase 3, FR-4.4).
    // Failures are logged and retried next hour; never fatal.
    // Payout worker (Phase 4, FR-5.5): dispatch pending payouts and poll
    // in-flight ones every 30s. The claim is atomic per row, so overlapping
    // ticks (or a future second instance) are safe.
    drogon::app().getLoop()->runEvery(30.0, []() {
        drogon::async_run([]() -> drogon::Task<void> {
            try {
                const int64_t progressed =
                    co_await magmapay::payments::processPendingPayouts(100);
                if (progressed > 0) {
                    LOG_INFO << "Payout worker progressed " << progressed
                             << " payout(s)";
                }
            } catch (const std::exception& e) {
                LOG_ERROR << "Payout worker failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Payout worker failed with unknown error";
            }
        });
    });
    drogon::app().getLoop()->runEvery(3600.0, []() {
        drogon::async_run([]() -> drogon::Task<void> {
            try {
                co_await magmapay::auth::cleanupExpiredTotp();
            } catch (const std::exception& e) {
                LOG_ERROR << "TOTP cleanup failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "TOTP cleanup failed with unknown error";
            }
            try {
                co_await magmapay::payments::checkRailFloatAlerts();
            } catch (const std::exception& e) {
                LOG_ERROR << "Rail float alert sweep failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Rail float alert sweep failed with unknown error";
            }
            try {
                co_await magmapay::payments::expireStalePayments(1800);
            } catch (const std::exception& e) {
                LOG_ERROR << "Payment expiry sweep failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Payment expiry sweep failed with unknown error";
            }
        });
    });
    // Load the gateway registry from the `gateway` table (Phase 2). Runs
    // async; until it lands the router simply reports no_route, and
    // GatewayHealthPlugin sweeps start once adapters register.
    drogon::async_run([]() -> drogon::Task<void> {
        co_await magmapay::gateway::GatewayRegistry::instance().loadFromDatabase();
    });
    // Run HTTP framework; this blocks in the internal event loop.
    drogon::app().run();
    return 0;
}
