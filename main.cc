#include <drogon/drogon.h>
#include <drogon/DrClassMap.h>
#include "core/auth/AuthService.h"
#include "filters/AuthFilter.h"
#include "filters/TenantFilter.h"
#include "filters/RbacFilter.h"
#include "gateways/registry/GatewayRegistry.h"
#include "core/payments/PaymentService.h"
#include "core/payments/PayoutService.h"
#include "core/settlement/SettlementService.h"
#include "core/settlement/ReconciliationService.h"
#include "core/webhooks/WebhookService.h"
#include "core/compliance/ComplianceService.h"
#include "core/ops/MaintenanceService.h"
#include "core/compliance/MonitoringService.h"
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
    // Settlement engine (Phase 6, FR-7.7): every minute, release due
    // pending collections per merchant policy (safeguarding-verified).
    // Idempotent per window, so overlapping ticks are safe.
    drogon::app().getLoop()->runEvery(60.0, []() {
        drogon::async_run([]() -> drogon::Task<void> {
            try {
                const magmapay::auth::IdentityCtx systemActor;
                const auto summary =
                    co_await magmapay::settlement::evaluateSettlements(
                        systemActor, "");
                if (summary.batchesReleased > 0 || summary.batchesHeld > 0) {
                    LOG_INFO << "Settlement tick: batches released="
                             << summary.batchesReleased
                             << " held=" << summary.batchesHeld
                             << " items released=" << summary.itemsReleased
                             << " held=" << summary.itemsHeld;
                }
            } catch (const std::exception& e) {
                LOG_ERROR << "Settlement evaluation failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Settlement evaluation failed with unknown error";
            }
        });
    });
    // Reconciliation matcher (Phase 6, FR-7.2): every 5 minutes, match any
    // ingested-but-unmatched rail statements.
    // Webhook delivery worker (Phase 7, FR-10): fan unpublished outbox
    // events out to merchant subscriptions and deliver due signed
    // webhooks with retry/backoff, every 15s. Claims are atomic, so
    // overlapping ticks are safe.
    drogon::app().getLoop()->runEvery(15.0, []() {
        drogon::async_run([]() -> drogon::Task<void> {
            try {
                const auto summary =
                    co_await magmapay::webhooks::runWebhookWorker();
                if (summary.deliveriesCreated > 0 ||
                    summary.deliveriesDelivered > 0 ||
                    summary.deliveriesFailed > 0) {
                    LOG_INFO << "Webhook tick: created="
                             << summary.deliveriesCreated
                             << " delivered=" << summary.deliveriesDelivered
                             << " failed=" << summary.deliveriesFailed;
                }
            } catch (const std::exception& e) {
                LOG_ERROR << "Webhook worker failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Webhook worker failed (unknown)";
            }
        });
    });
    // Compliance monitoring (Phase 8, FR-16.3): velocity/structuring
    // evaluation over recent payouts every 5 minutes. Idempotent via the
    // open-alert dedupe key.
    drogon::app().getLoop()->runEvery(300.0, []() {
        drogon::async_run([]() -> drogon::Task<void> {
            try {
                const auto summary =
                    co_await magmapay::compliance::runMonitoringEvaluation();
                if (summary.alertsCreated > 0) {
                    LOG_INFO << "Monitoring tick: rules="
                             << summary.rulesRun
                             << " merchants=" << summary.merchantsEvaluated
                             << " alerts created=" << summary.alertsCreated;
                }
            } catch (const std::exception& e) {
                LOG_ERROR << "Compliance monitoring failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Compliance monitoring failed (unknown)";
            }
        });
    });
    drogon::app().getLoop()->runEvery(300.0, []() {
        drogon::async_run([]() -> drogon::Task<void> {
            try {
                const magmapay::auth::IdentityCtx systemActor;
                co_await magmapay::recon::matchStatement(systemActor, "", "");
            } catch (const std::exception& e) {
                LOG_ERROR << "Reconciliation matching failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Reconciliation matching failed (unknown)";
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
            try {
                // Retention (Phase 8, FR-16.7): scrub audited PII beyond
                // the configured horizon (default 5 years). Batched and
                // idempotent inside a GUC-gated transaction.
                const magmapay::auth::IdentityCtx systemActor;
                (void)co_await magmapay::compliance::runRetentionJob(systemActor, "");
            } catch (const std::exception& e) {
                LOG_ERROR << "Audit retention failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Audit retention failed (unknown)";
            }
            try {
                // Maintenance (Phase 9, §8.1): partition ensure, reporting
                // rollup refresh, bounded pruning of aged operational rows.
                // Idempotent and batch-bounded; safe across replicas.
                const magmapay::auth::IdentityCtx systemActor;
                (void)co_await magmapay::ops::runMaintenanceTick(systemActor, "");
            } catch (const std::exception& e) {
                LOG_ERROR << "Maintenance tick failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Maintenance tick failed (unknown)";
            }
            try {
                // Pick up gateways enabled/disabled/edited in the DB.
                co_await magmapay::gateway::GatewayRegistry::instance()
                    .loadFromDatabase();
            } catch (const std::exception& e) {
                LOG_ERROR << "Gateway registry reload failed: " << e.what();
            } catch (...) {
                LOG_ERROR << "Gateway registry reload failed with unknown error";
            }
        });
    });
    // Load the gateway registry from the `gateway` table (Phase 2). Runs
    // async; until it lands the router simply reports no_route, and
    // GatewayHealthPlugin sweeps start once adapters register.
    drogon::async_run([]() -> drogon::Task<void> {
        try {
            auto& registry = magmapay::gateway::GatewayRegistry::instance();
            for (int attempt = 0; attempt < 240; ++attempt) {
                if (co_await registry.loadFromDatabase()) break;
                co_await drogon::sleepCoro(drogon::app().getLoop(), 0.25);
            }
        } catch (const std::exception& e) {
            LOG_ERROR << "Gateway registry startup load failed: " << e.what();
        } catch (...) {
            LOG_ERROR << "Gateway registry startup load failed (unknown)";
        }
    });
    // Controllers bind filters by short name ("AuthFilter", ...), but
    // Drogon's reflection registers namespaced classes under their qualified
    // name ("magmapay::AuthFilter"). Register short-name aliases so route
    // binding resolves them.
    drogon::DrClassMap::registerClass(
        "AuthFilter",
        []() -> drogon::DrObjectBase* { return new magmapay::AuthFilter(); },
        []() -> std::shared_ptr<drogon::DrObjectBase> {
            return std::make_shared<magmapay::AuthFilter>();
        });
    drogon::DrClassMap::registerClass(
        "TenantFilter",
        []() -> drogon::DrObjectBase* { return new magmapay::TenantFilter(); },
        []() -> std::shared_ptr<drogon::DrObjectBase> {
            return std::make_shared<magmapay::TenantFilter>();
        });
    drogon::DrClassMap::registerClass(
        "RbacFilter",
        []() -> drogon::DrObjectBase* { return new magmapay::RbacFilter(); },
        []() -> std::shared_ptr<drogon::DrObjectBase> {
            return std::make_shared<magmapay::RbacFilter>();
        });
    // Run HTTP framework; this blocks in the internal event loop.
    drogon::app().run();
    return 0;
}
