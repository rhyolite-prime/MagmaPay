#include "ComplianceService.h"
#include "PlatformConfig.h"
#include "../audit/AuditService.h"
#include "../auth/Crypto.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <algorithm>
#include <cctype>
#include <ctime>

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

bool hasComplianceRole(const auth::IdentityCtx& ctx) {
    return ctx.isPlatform() &&
           (ctx.role == "super_admin" || ctx.role == "operator" ||
            ctx.role == "compliance");
}

void requireComplianceRole(const auth::IdentityCtx& ctx) {
    if (!hasComplianceRole(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform compliance role required");
    }
}

std::string lowerOf(std::string v) {
    std::transform(v.begin(), v.end(), v.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return v;
}

const char* kAlertCols =
    "id::text AS id, merchant_id::text AS merchant_id, rule_code, severity,"
    " status, subject_type, subject_id, summary, details, assigned_to::text"
    " AS assigned_to, resolution_note, created_at::text AS created_at,"
    " updated_at::text AS updated_at, resolved_at::text AS resolved_at";

Json::Value alertToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = row["merchant_id"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["merchant_id"]));
    j["ruleCode"] = fieldStr(row["rule_code"]);
    j["severity"] = fieldStr(row["severity"]);
    j["status"] = fieldStr(row["status"]);
    j["subjectType"] = fieldStr(row["subject_type"]);
    j["subjectId"] = fieldStr(row["subject_id"]);
    j["summary"] = fieldStr(row["summary"]);
    j["details"] = row["details"].isNull()
                       ? Json::Value(Json::objectValue)
                       : row["details"].as<Json::Value>();
    j["assignedTo"] = row["assigned_to"].isNull()
                           ? Json::nullValue
                           : Json::Value(fieldStr(row["assigned_to"]));
    j["resolutionNote"] = fieldStr(row["resolution_note"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    j["resolvedAt"] = row["resolved_at"].isNull()
                           ? Json::nullValue
                           : Json::Value(fieldStr(row["resolved_at"]));
    return j;
}

std::string utcNowIso() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

}  // namespace

drogon::Task<Json::Value> listAlerts(const auth::IdentityCtx& ctx,
                                     const std::string& merchantIdIn,
                                     const std::string& status,
                                     const std::string& severity, int limit) {
    const std::string merchantId =
        ctx.isMerchant() ? ctx.merchantId : merchantIdIn;
    if (ctx.isMerchant() && merchantId.empty()) {
        throw ApiError::forbidden("forbidden", "No merchant context");
    }
    if (!ctx.isMerchant() && !hasComplianceRole(ctx) &&
        ctx.role != "finance_admin") {
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    auto db = requireDb();
    const std::string sql =
        std::string("SELECT ") + kAlertCols +
        " FROM compliance_alert"
        " WHERE ($1 = '' OR merchant_id = $1::uuid)"
        " AND ($2 = '' OR status = $2)"
        " AND ($3 = '' OR severity = $3)"
        " ORDER BY created_at DESC LIMIT $4";
    auto rows = co_await db->execSqlCoro(sql, merchantId, status, severity,
                                         static_cast<int64_t>(limit));
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(alertToJson(row));
    co_return out;
}

drogon::Task<Json::Value> updateAlert(const auth::IdentityCtx& ctx,
                                      const std::string& alertId,
                                      const std::string& status,
                                      const std::string& assignedTo,
                                      const std::string& note,
                                      const std::string& ipAddress) {
    requireComplianceRole(ctx);
    if (status != "acknowledged" && status != "escalated" &&
        status != "closed" && status != "open") {
        throw ApiError::badRequest(
            "invalid_status",
            "status must be open, acknowledged, escalated or closed");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kAlertCols +
        " FROM compliance_alert WHERE id = $1::uuid FOR UPDATE";
    auto before = co_await tx->execSqlCoro(selectSql, alertId);
    if (before.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("alert_not_found", "Alert not found");
    }
    const Json::Value beforeJson = alertToJson(before[0]);
    const std::string current = fieldStr(before[0]["status"]);
    if (current == "closed" && status != "open") {
        if (tx) tx->rollback();
        throw ApiError::conflict("alert_closed", "Alert is already closed");
    }
    const std::string updateSql =
        std::string("UPDATE compliance_alert SET status = $1,"
                    " assigned_to = CASE WHEN $2 <> '' THEN $2::uuid"
                    "   ELSE assigned_to END,"
                    " resolution_note = CASE WHEN $3 <> '' THEN $3"
                    "   ELSE resolution_note END,"
                    " resolved_at = CASE WHEN $1 = 'closed' THEN now()"
                    "   WHEN $1 = 'open' THEN NULL ELSE resolved_at END,"
                    " updated_at = now() WHERE id = $4::uuid RETURNING ") +
        kAlertCols;
    auto rows = co_await tx->execSqlCoro(updateSql, status, assignedTo, note,
                                         alertId);
    Json::Value out = alertToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.alert.update", "compliance_alert", alertId);
    rec.merchantId = fieldStr(before[0]["merchant_id"]);
    rec.ipAddress = ipAddress;
    rec.beforeState = beforeJson;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("compliance_unavailable",
                                    "Compliance service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> opsSummary(const auth::IdentityCtx& ctx) {
    if (!ctx.isPlatform() ||
        !(ctx.role == "super_admin" || ctx.role == "operator" ||
          ctx.role == "compliance" || ctx.role == "finance_admin")) {
        throw ApiError::forbidden("forbidden",
                                  "Platform operations role required");
    }
    auto db = requireDb();
    Json::Value out;
    out["generatedAt"] = utcNowIso();

    auto txnRows = co_await db->execSqlCoro(
        "SELECT count(*) AS total,"
        " count(*) FILTER (WHERE status = 'succeeded') AS succeeded,"
        " count(*) FILTER (WHERE status = 'failed') AS failed,"
        " COALESCE(SUM(amount_minor) FILTER (WHERE status = 'succeeded'),0)"
        "   ::bigint AS volume_minor"
        " FROM \"transaction\""
        " WHERE created_at >= now() - interval '24 hours'");
    Json::Value txn24;
    txn24["total"] = txnRows[0]["total"].as<int64_t>();
    txn24["succeeded"] = txnRows[0]["succeeded"].as<int64_t>();
    txn24["failed"] = txnRows[0]["failed"].as<int64_t>();
    txn24["volumeMinor"] = txnRows[0]["volume_minor"].as<int64_t>();
    out["transactions24h"] = txn24;

    auto counts = co_await db->execSqlCoro(
        "SELECT"
        " (SELECT count(*) FROM \"transaction\" WHERE type = 'payout'"
        "   AND status = 'pending') AS payouts_pending,"
        " (SELECT count(*) FROM webhook_delivery WHERE status = 'dead')"
        "   AS webhooks_dead,"
        " (SELECT count(*) FROM reconciliation_break WHERE status = 'open')"
        "   AS recon_breaks_open,"
        " (SELECT count(*) FROM compliance_alert WHERE status = 'open'"
        "   AND severity = 'critical') AS alerts_critical_open,"
        " (SELECT count(*) FROM compliance_alert WHERE status = 'open')"
        "   AS alerts_open,"
        " (SELECT count(*) FROM settlement_batch WHERE status = 'held')"
        "   AS batches_held,"
        " (SELECT count(*) FROM regulatory_return WHERE due_at < now()"
        "   AND status IN ('prepared','checked','submitted')) AS returns_overdue");
    Json::Value queues;
    queues["pendingPayouts"] = counts[0]["payouts_pending"].as<int64_t>();
    queues["deadWebhooks"] = counts[0]["webhooks_dead"].as<int64_t>();
    queues["openReconBreaks"] = counts[0]["recon_breaks_open"].as<int64_t>();
    queues["openAlerts"] = counts[0]["alerts_open"].as<int64_t>();
    queues["criticalAlerts"] = counts[0]["alerts_critical_open"].as<int64_t>();
    queues["heldSettlementBatches"] = counts[0]["batches_held"].as<int64_t>();
    queues["overdueReturns"] = counts[0]["returns_overdue"].as<int64_t>();
    out["queues"] = queues;

    auto merchantRows = co_await db->execSqlCoro(
        "SELECT kyc_status, count(*) AS c FROM merchant"
        " GROUP BY kyc_status ORDER BY kyc_status");
    Json::Value byKyc(Json::objectValue);
    for (const auto& r : merchantRows) {
        byKyc[fieldStr(r["kyc_status"])] = r["c"].as<int64_t>();
    }
    out["merchantsByKycStatus"] = byKyc;

    auto floatRows = co_await db->execSqlCoro(
        "SELECT account_type, currency,"
        " COALESCE(SUM(balance_minor),0)::bigint AS bal"
        " FROM safeguarding_account GROUP BY account_type, currency"
        " ORDER BY account_type, currency");
    Json::Value floats(Json::objectValue);
    for (const auto& r : floatRows) {
        floats[fieldStr(r["account_type"]) + ":" +
               fieldStr(r["currency"])] = r["bal"].as<int64_t>();
    }
    out["safeguardingBalancesMinor"] = floats;

    Json::Value slo;
    slo["webhookDeadLetter"] = counts[0]["webhooks_dead"].as<int64_t>() > 0;
    slo["reconBreaksOpen"] = counts[0]["recon_breaks_open"].as<int64_t>() > 0;
    slo["criticalAlertOpen"] =
        counts[0]["alerts_critical_open"].as<int64_t>() > 0;
    slo["settlementHeld"] = counts[0]["batches_held"].as<int64_t>() > 0;
    slo["returnsOverdue"] = counts[0]["returns_overdue"].as<int64_t>() > 0;
    out["sloBreaches"] = slo;
    co_return out;
}

drogon::Task<Json::Value> eraseSubject(const auth::IdentityCtx& ctx,
                                       const std::string& merchantId,
                                       const std::string& emailIn,
                                       const std::string& reason,
                                       const std::string& ipAddress) {
    requireComplianceRole(ctx);
    const std::string email = lowerOf(emailIn);
    if (merchantId.empty() || email.empty()) {
        throw ApiError::badRequest("merchant_and_email_required",
                                   "merchantId and email are required");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto users = co_await tx->execSqlCoro(
        "SELECT id::text AS id FROM merchant_user"
        " WHERE merchant_id = $1::uuid AND email = $2 FOR UPDATE",
        merchantId, email);
    if (users.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("subject_not_found",
                                 "Merchant user not found");
    }
    const std::string userId = fieldStr(users[0]["id"]);

    // Scrub the subject's PII from the audit trail via the retention path
    // (trigger forces scrubbed shape; we additionally clear actor_id).
    co_await tx->execSqlCoro(
        "SELECT set_config('magmapay.audit_retention', 'on', true)");
    auto scrubbed = co_await tx->execSqlCoro(
        "UPDATE audit_log SET actor_id = ''"
        " WHERE actor_email = $1 OR actor_id = $2",
        email, userId);
    const int64_t scrubbedCount = scrubbed.affectedRows();

    co_await tx->execSqlCoro(
        "UPDATE merchant_user SET status = 'disabled',"
        " session_version = session_version + 1, updated_at = now()"
        " WHERE id = $1::uuid",
        userId);
    co_await tx->execSqlCoro(
        "DELETE FROM user_totp_credential"
        " WHERE subject_type = 'merchant_user' AND subject_id = $1::uuid",
        userId);
    co_await tx->execSqlCoro(
        "DELETE FROM user_totp_challenge"
        " WHERE subject_type = 'merchant_user' AND subject_id = $1::uuid",
        userId);
    co_await tx->execSqlCoro(
        "DELETE FROM user_totp_rate_limit"
        " WHERE subject_type = 'merchant_user' AND subject_id = $1::uuid",
        userId);

    Json::Value out;
    out["merchantId"] = merchantId;
    out["userId"] = userId;
    out["emailHash"] = crypto::sha256Hex(email);
    out["auditRowsScrubbed"] = scrubbedCount;
    out["reason"] = reason;

    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.erasure", "merchant_user", userId);
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["emailHash"] = crypto::sha256Hex(email);
    after["auditRowsScrubbed"] = scrubbedCount;
    after["reason"] = reason;
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("compliance_unavailable",
                                    "Compliance service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> runRetentionJob(const auth::IdentityCtx& ctx,
                                          const std::string& ipAddress) {
    // System tick passes an empty IdentityCtx; HTTP callers need the role.
    if (!ctx.subjectId.empty()) requireComplianceRole(ctx);
    auto db = requireDb();
    const int64_t days =
        co_await configInt64(db, "audit_retention_days", 1825);
    const int64_t scrubbed = co_await audit::runAuditRetention(db, days);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.audit_retention.run", "audit_log", "");
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["retentionDays"] = days;
    after["scrubbedRows"] = scrubbed;
    rec.afterState = after;
    co_await audit::record(db, rec);
    Json::Value out;
    out["retentionDays"] = days;
    out["scrubbedRows"] = scrubbed;
    co_return out;
}

}  // namespace magmapay::compliance
