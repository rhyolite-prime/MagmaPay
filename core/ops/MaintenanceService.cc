#include "MaintenanceService.h"
#include "../audit/AuditService.h"
#include "../compliance/PlatformConfig.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <optional>

namespace magmapay::ops {
namespace {

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("ops_unavailable",
                                    "Operations service unavailable");
    }
    return db;
}

// The hourly system tick passes an empty IdentityCtx; HTTP callers must be
// platform ops roles (mirrors the ops-summary gate).
void requireOpsAccess(const auth::IdentityCtx& ctx) {
    if (ctx.subjectId.empty()) return;  // system tick
    if (!ctx.isPlatform() ||
        !(ctx.role == "super_admin" || ctx.role == "operator" ||
          ctx.role == "compliance" || ctx.role == "finance_admin")) {
        throw ApiError::forbidden("forbidden",
                                  "Platform operations role required");
    }
}

// Bounded batched delete: repeat `DELETE ... WHERE id IN (SELECT id ... LIMIT
// $batch)` until a short batch or the batch cap. Returns rows deleted.
// $daysBind (when non-empty) is the retention window in days, bound as TEXT
// so `($1 || ' days')::interval` type-resolves (interval arithmetic on an
// untyped parameter is ambiguous).
drogon::Task<int64_t> pruneBatched(const drogon::orm::DbClientPtr& db,
                                   const std::string& label,
                                   const std::string& table,
                                   const std::string& whereClause,
                                   const std::string& daysBind,
                                   int64_t batchSize, int maxBatches) {
    int64_t total = 0;
    for (int batch = 0; batch < maxBatches; ++batch) {
        const std::string sql =
            "DELETE FROM " + table + " WHERE id IN (SELECT id FROM " + table +
            " WHERE " + whereClause +
            " ORDER BY created_at LIMIT " + std::to_string(batchSize) + ")";
        std::optional<drogon::orm::Result> res;
        if (daysBind.empty()) {
            res = co_await db->execSqlCoro(sql);
        } else {
            res = co_await db->execSqlCoro(sql, daysBind);
        }
        const int64_t n = static_cast<int64_t>(res->affectedRows());
        total += n;
        if (n < batchSize) break;
    }
    if (total > 0) {
        LOG_INFO << "Maintenance pruned " << total << " aged row(s) from " << label;
    }
    co_return total;
}

}  // namespace

drogon::Task<Json::Value> runMaintenanceTick(const auth::IdentityCtx& ctx,
                                             const std::string& ipAddress) {
    requireOpsAccess(ctx);
    auto db = requireDb();

    // --- partition maintenance -------------------------------------------
    int64_t ledgerPartitions = 0;
    int64_t auditPartitions = 0;
    {
        auto rows = co_await db->execSqlCoro(
            "SELECT ensure_ledger_entry_partitions(6) AS created");
        if (!rows.empty()) ledgerPartitions = rows[0]["created"].as<int64_t>();
    }
    {
        auto rows = co_await db->execSqlCoro(
            "SELECT ensure_audit_log_partitions(6) AS created");
        if (!rows.empty()) auditPartitions = rows[0]["created"].as<int64_t>();
    }

    // --- reporting rollup refresh ----------------------------------------
    const int64_t rollupDaysBack =
        co_await compliance::configInt64(db, "rollup_refresh_days_back", 3);
    int64_t rollupRows = 0;
    {
        auto rows = co_await db->execSqlCoro(
            "SELECT refresh_reporting_rollup_recent($1::int) AS rows",
            static_cast<int32_t>(rollupDaysBack));
        if (!rows.empty()) rollupRows = rows[0]["rows"].as<int64_t>();
    }

    // --- retention pruning (operational tables only) ----------------------
    const int64_t deliveryDays = co_await compliance::configInt64(
        db, "webhook_delivery_retention_days", 90);
    const int64_t deadDays = co_await compliance::configInt64(
        db, "webhook_dead_retention_days", 365);
    const int64_t outboxDays =
        co_await compliance::configInt64(db, "outbox_retention_days", 30);
    const int64_t erpDays =
        co_await compliance::configInt64(db, "erp_log_retention_days", 180);

    constexpr int64_t kBatch = 1000;
    constexpr int kMaxBatches = 20;

    const int64_t prunedDeliveries = co_await pruneBatched(
        db, "webhook_delivery(delivered)", "webhook_delivery",
        "status = 'delivered' AND created_at < now() - ($1 || ' days')::interval",
        std::to_string(deliveryDays), kBatch, kMaxBatches);
    const int64_t prunedDead = co_await pruneBatched(
        db, "webhook_delivery(dead)", "webhook_delivery",
        "status = 'dead' AND created_at < now() - ($1 || ' days')::interval",
        std::to_string(deadDays), kBatch, kMaxBatches);
    const int64_t prunedOutbox = co_await pruneBatched(
        db, "outbox_event(published)", "outbox_event",
        "published_at IS NOT NULL AND published_at < now() - ($1 || ' days')::interval",
        std::to_string(outboxDays), kBatch, kMaxBatches);
    const int64_t prunedErpLogs = co_await pruneBatched(
        db, "erp_sync_log", "erp_sync_log",
        "created_at < now() - ($1 || ' days')::interval",
        std::to_string(erpDays), kBatch, kMaxBatches);

    Json::Value out;
    out["ledgerPartitionsCreated"] = ledgerPartitions;
    out["auditPartitionsCreated"] = auditPartitions;
    out["rollupRowsRefreshed"] = rollupRows;
    out["prunedWebhookDeliveries"] = prunedDeliveries;
    out["prunedDeadDeliveries"] = prunedDead;
    out["prunedOutboxEvents"] = prunedOutbox;
    out["prunedErpSyncLogs"] = prunedErpLogs;

    audit::AuditRecord rec =
        audit::forIdentity(ctx, "ops.maintenance.run", "maintenance", "");
    rec.ipAddress = ipAddress;
    rec.afterState = out;
    co_await audit::record(db, rec);

    if (ledgerPartitions > 0 || auditPartitions > 0 || prunedDeliveries > 0 ||
        prunedDead > 0 || prunedOutbox > 0 || prunedErpLogs > 0) {
        LOG_INFO << "Maintenance tick: ledgerPartitions=" << ledgerPartitions
                 << " auditPartitions=" << auditPartitions
                 << " rollupRows=" << rollupRows
                 << " prunedDeliveries=" << prunedDeliveries
                 << " prunedDead=" << prunedDead
                 << " prunedOutbox=" << prunedOutbox
                 << " prunedErpLogs=" << prunedErpLogs;
    }
    co_return out;
}

}  // namespace magmapay::ops
