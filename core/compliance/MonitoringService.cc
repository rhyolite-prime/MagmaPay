#include "MonitoringService.h"
#include "MonitoringRules.h"
#include "../audit/AuditService.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <ctime>
#include <set>

namespace magmapay::compliance {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

drogon::orm::DbClientPtr requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("db_unavailable",
                                    "Database not available");
    }
    return db;
}

void requireComplianceRole(const auth::IdentityCtx& ctx) {
    if (!ctx.isPlatform() ||
        !(ctx.role == "super_admin" || ctx.role == "operator" ||
          ctx.role == "compliance" || ctx.role == "finance_admin")) {
        throw ApiError::forbidden("forbidden",
                                  "Platform compliance role required");
    }
}

int64_t optInt(const drogon::orm::Field& f) {
    return f.isNull() ? -1 : f.as<int64_t>();
}

MonitoringRuleDef ruleFromRow(const drogon::orm::Row& row) {
    MonitoringRuleDef r;
    r.code = fieldStr(row["code"]);
    r.metric = fieldStr(row["metric"]);
    r.severity = fieldStr(row["severity"]);
    r.windowSeconds = optInt(row["window_seconds"]) < 0
                          ? 3600
                          : row["window_seconds"].as<int64_t>();
    r.thresholdCount = optInt(row["threshold_count"]);
    r.thresholdMinor = optInt(row["threshold_minor"]);
    r.maxSingleMinor = optInt(row["max_single_minor"]);
    return r;
}

Json::Value ruleToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["code"] = fieldStr(row["code"]);
    j["name"] = fieldStr(row["name"]);
    j["description"] = fieldStr(row["description"]);
    j["metric"] = fieldStr(row["metric"]);
    j["windowSeconds"] = row["window_seconds"].as<int64_t>();
    j["thresholdCount"] = row["threshold_count"].isNull()
                               ? Json::nullValue
                               : Json::Value(row["threshold_count"].as<int64_t>());
    j["thresholdMinor"] = row["threshold_minor"].isNull()
                               ? Json::nullValue
                               : Json::Value(row["threshold_minor"].as<int64_t>());
    j["maxSingleMinor"] = row["max_single_minor"].isNull()
                               ? Json::nullValue
                               : Json::Value(row["max_single_minor"].as<int64_t>());
    j["severity"] = fieldStr(row["severity"]);
    j["enabled"] = row["enabled"].as<bool>();
    return j;
}

const char* kRuleCols =
    "code, name, description, metric, window_seconds, threshold_count,"
    " threshold_minor, max_single_minor, severity, enabled";

}  // namespace

drogon::Task<MonitoringRunSummary> runMonitoringEvaluation() {
    MonitoringRunSummary summary;
    auto db = requireDb();
    auto ruleRows = co_await db->execSqlCoro(
        std::string("SELECT ") + kRuleCols +
        " FROM monitoring_rule WHERE enabled = true ORDER BY code");
    std::vector<MonitoringRuleDef> rules;
    int64_t maxWindow = 0;
    for (const auto& row : ruleRows) {
        MonitoringRuleDef r = ruleFromRow(row);
        maxWindow = std::max(maxWindow, r.windowSeconds);
        rules.push_back(r);
    }
    if (rules.empty()) co_return summary;
    summary.rulesRun = static_cast<int>(rules.size());
    if (maxWindow <= 0) maxWindow = 3600;

    // Merchants with succeeded activity inside the widest window.
    auto merchants = co_await db->execSqlCoro(
        "SELECT DISTINCT merchant_id::text AS merchant_id FROM \"transaction\""
        " WHERE status = 'succeeded'"
        " AND type IN ('inflow','payout','transfer')"
        " AND created_at >= now() - ($1 || ' seconds')::interval",
        std::to_string(maxWindow));
    const int64_t nowEpoch = static_cast<int64_t>(std::time(nullptr));

    for (const auto& m : merchants) {
        const std::string merchantId = fieldStr(m["merchant_id"]);
        ++summary.merchantsEvaluated;
        auto txRows = co_await db->execSqlCoro(
            "SELECT id::text AS id, amount_minor,"
            " extract(epoch from created_at)::bigint AS epoch_seconds"
            " FROM \"transaction\""
            " WHERE merchant_id = $1::uuid AND status = 'succeeded'"
            " AND type IN ('inflow','payout','transfer')"
            " AND created_at >= now() - ($2 || ' seconds')::interval"
            " ORDER BY created_at LIMIT 5000",
            merchantId, std::to_string(maxWindow));
        std::vector<TxnPoint> txns;
        txns.reserve(txRows.size());
        for (const auto& t : txRows) {
            TxnPoint p;
            p.id = fieldStr(t["id"]);
            p.amountMinor = t["amount_minor"].as<int64_t>();
            p.epochSeconds = t["epoch_seconds"].as<int64_t>();
            txns.push_back(std::move(p));
        }

        for (const auto& rule : rules) {
            const auto breaches =
                evaluateMonitoringRule(rule, txns, nowEpoch);
            for (const auto& breach : breaches) {
                const std::string dedupe = monitoringDedupeKey(
                    rule.code, merchantId, nowEpoch, rule.windowSeconds);
                Json::Value details;
                details["ruleCode"] = rule.code;
                details["metric"] = rule.metric;
                details["windowSeconds"] = rule.windowSeconds;
                details["observedCount"] = breach.observedCount;
                details["observedMinor"] = breach.observedMinor;
                details["thresholdCount"] = breach.thresholdCount;
                details["thresholdMinor"] = breach.thresholdMinor;
                auto inserted = co_await db->execSqlCoro(
                    "INSERT INTO compliance_alert (merchant_id, rule_code,"
                    " severity, status, subject_type, subject_id, summary,"
                    " details, dedupe_key)"
                    " VALUES ($1::uuid, $2, $3, 'open', 'merchant', $1, $4,"
                    " $5::jsonb, $6)"
                    " ON CONFLICT (dedupe_key)"
                    " WHERE dedupe_key <> '' AND status = 'open' DO NOTHING"
                    " RETURNING id",
                    merchantId, rule.code, breach.severity, breach.summary,
                    details.toStyledString(), dedupe);
                if (!inserted.empty()) ++summary.alertsCreated;
            }
        }
    }
    co_return summary;
}

drogon::Task<Json::Value> listMonitoringRules(const auth::IdentityCtx& ctx) {
    requireComplianceRole(ctx);
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        std::string("SELECT ") + kRuleCols +
        " FROM monitoring_rule ORDER BY code");
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(ruleToJson(row));
    co_return out;
}

drogon::Task<Json::Value> updateMonitoringRule(const auth::IdentityCtx& ctx,
                                               const std::string& code,
                                               bool hasEnabled, bool enabled,
                                               int64_t thresholdCount,
                                               int64_t thresholdMinor,
                                               const std::string& severity,
                                               const std::string& ipAddress) {
    requireComplianceRole(ctx);
    if (!severity.empty() && severity != "low" && severity != "medium" &&
        severity != "high" && severity != "critical") {
        throw ApiError::badRequest("invalid_severity",
                                   "severity must be low|medium|high|critical");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kRuleCols +
        " FROM monitoring_rule WHERE code = $1 FOR UPDATE";
    auto before = co_await tx->execSqlCoro(selectSql, code);
    if (before.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("rule_not_found", "Monitoring rule not found");
    }
    const Json::Value beforeJson = ruleToJson(before[0]);
    const std::string updateSql =
        std::string("UPDATE monitoring_rule SET"
                    " enabled = CASE WHEN $1::boolean THEN $2::boolean"
                    "   ELSE enabled END,"
                    " threshold_count = CASE WHEN $3::bigint >= 0 THEN $3::bigint"
                    "   ELSE threshold_count END,"
                    " threshold_minor = CASE WHEN $4::bigint >= 0 THEN $4::bigint"
                    "   ELSE threshold_minor END,"
                    " severity = CASE WHEN $5 <> '' THEN $5"
                    "   ELSE severity END,"
                    " updated_at = now() WHERE code = $6 RETURNING ") +
        kRuleCols;
    auto rows = co_await tx->execSqlCoro(
        updateSql, hasEnabled, enabled, thresholdCount, thresholdMinor,
        severity, code);
    Json::Value out = ruleToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.monitoring_rule.update", "monitoring_rule", code);
    rec.ipAddress = ipAddress;
    rec.beforeState = beforeJson;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("monitoring_unavailable",
                                    "Monitoring service unavailable");
    }
    co_return out;
}

}  // namespace magmapay::compliance
