#include "SarService.h"
#include "ReturnsCalc.h"
#include "../audit/AuditService.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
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

void requireSarRole(const auth::IdentityCtx& ctx) {
    if (!ctx.isPlatform() ||
        !(ctx.role == "super_admin" || ctx.role == "operator" ||
          ctx.role == "compliance")) {
        throw ApiError::forbidden("forbidden",
                                  "Platform compliance role required");
    }
}

const char* kCaseCols =
    "id::text AS id, alert_id::text AS alert_id,"
    " merchant_id::text AS merchant_id, subject_name, subject_ref,"
    " narrative, status, fiu_reference, filed_at::text AS filed_at,"
    " export_count, last_export_hash, created_at::text AS created_at,"
    " updated_at::text AS updated_at";

Json::Value caseToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["alertId"] = row["alert_id"].isNull()
                       ? Json::nullValue
                       : Json::Value(fieldStr(row["alert_id"]));
    j["merchantId"] = row["merchant_id"].isNull()
                           ? Json::nullValue
                           : Json::Value(fieldStr(row["merchant_id"]));
    j["subjectName"] = fieldStr(row["subject_name"]);
    j["subjectRef"] = fieldStr(row["subject_ref"]);
    j["narrative"] = fieldStr(row["narrative"]);
    j["status"] = fieldStr(row["status"]);
    j["fiuReference"] = fieldStr(row["fiu_reference"]);
    j["filedAt"] = row["filed_at"].isNull()
                       ? Json::nullValue
                       : Json::Value(fieldStr(row["filed_at"]));
    j["exportCount"] = row["export_count"].as<int>();
    j["lastExportHash"] = fieldStr(row["last_export_hash"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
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

drogon::Task<Json::Value> createSarCase(const auth::IdentityCtx& ctx,
                                        const std::string& alertId,
                                        const std::string& merchantId,
                                        const std::string& subjectName,
                                        const std::string& subjectRef,
                                        const std::string& narrative,
                                        const std::string& ipAddress) {
    requireSarRole(ctx);
    if (narrative.empty()) {
        throw ApiError::badRequest("narrative_required",
                                   "A SAR narrative is required");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    std::string resolvedMerchant = merchantId;
    if (!alertId.empty()) {
        auto alert = co_await tx->execSqlCoro(
            "SELECT merchant_id::text AS merchant_id, summary"
            " FROM compliance_alert WHERE id = $1::uuid",
            alertId);
        if (alert.empty()) {
            if (tx) tx->rollback();
            throw ApiError::notFound("alert_not_found", "Alert not found");
        }
        if (resolvedMerchant.empty()) {
            resolvedMerchant = fieldStr(alert[0]["merchant_id"]);
        }
    }
    const std::string insertSql =
        std::string("INSERT INTO sar_case (alert_id, merchant_id,"
                    " subject_name, subject_ref, narrative, created_by)"
                    " VALUES (CASE WHEN $1 = '' THEN NULL ELSE $1::uuid END,"
                    " CASE WHEN $2 = '' THEN NULL ELSE $2::uuid END,"
                    " $3, $4, $5, $6::uuid) RETURNING ") +
        kCaseCols;
    auto rows = co_await tx->execSqlCoro(insertSql, alertId, resolvedMerchant,
                                         subjectName, subjectRef, narrative,
                                         ctx.subjectId);
    Json::Value out = caseToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(ctx, "compliance.sar.create",
                                                "sar_case",
                                                fieldStr(rows[0]["id"]));
    rec.merchantId = resolvedMerchant;
    rec.ipAddress = ipAddress;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("sar_unavailable",
                                    "SAR service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> listSarCases(const auth::IdentityCtx& ctx,
                                       const std::string& status,
                                       const std::string& merchantId) {
    // Merchants may list only their own cases; platform sees all.
    auto db = requireDb();
    const std::string effectiveMerchant =
        ctx.isMerchant() ? ctx.merchantId : merchantId;
    if (!ctx.isMerchant() && !ctx.isPlatform()) {
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    if (ctx.isPlatform()) requireSarRole(ctx);
    const std::string sql =
        std::string("SELECT ") + kCaseCols +
        " FROM sar_case WHERE ($1 = '' OR status = $1)"
        " AND ($2 = '' OR merchant_id = $2::uuid)"
        " ORDER BY created_at DESC LIMIT 200";
    auto rows = co_await db->execSqlCoro(sql, status, effectiveMerchant);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(caseToJson(row));
    co_return out;
}

drogon::Task<Json::Value> getSarCase(const auth::IdentityCtx& ctx,
                                     const std::string& caseId) {
    if (ctx.isPlatform()) requireSarRole(ctx);
    auto db = requireDb();
    const std::string sql =
        std::string("SELECT ") + kCaseCols +
        " FROM sar_case WHERE id = $1::uuid";
    auto rows = co_await db->execSqlCoro(sql, caseId);
    if (rows.empty()) {
        throw ApiError::notFound("case_not_found", "SAR case not found");
    }
    if (ctx.isMerchant() &&
        fieldStr(rows[0]["merchant_id"]) != ctx.merchantId) {
        throw ApiError::forbidden("forbidden",
                                  "Merchants can only access their own cases");
    }
    co_return caseToJson(rows[0]);
}

drogon::Task<Json::Value> transitionSarCase(const auth::IdentityCtx& ctx,
                                            const std::string& caseId,
                                            const std::string& transition,
                                            const std::string& fiuReference,
                                            const std::string& ipAddress) {
    requireSarRole(ctx);
    if (transition != "approve" && transition != "reject" &&
        transition != "file") {
        throw ApiError::badRequest("invalid_transition",
                                   "transition must be approve, reject or file");
    }
    if (transition == "file" && fiuReference.empty()) {
        throw ApiError::badRequest(
            "fiu_reference_required",
            "An FIU reference is required to file a SAR");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kCaseCols +
        " FROM sar_case WHERE id = $1::uuid FOR UPDATE";
    auto before = co_await tx->execSqlCoro(selectSql, caseId);
    if (before.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("case_not_found", "SAR case not found");
    }
    const Json::Value beforeJson = caseToJson(before[0]);
    const std::string status = fieldStr(before[0]["status"]);
    std::string newStatus;
    if (transition == "approve") {
        if (status != "draft") {
            if (tx) tx->rollback();
            throw ApiError::conflict("invalid_transition",
                                     "Only draft cases can be approved");
        }
        newStatus = "approved";
    } else if (transition == "reject") {
        if (status != "draft" && status != "approved") {
            if (tx) tx->rollback();
            throw ApiError::conflict("invalid_transition",
                                     "Case can no longer be rejected");
        }
        newStatus = "rejected";
    } else {
        if (status != "approved") {
            if (tx) tx->rollback();
            throw ApiError::conflict("invalid_transition",
                                     "Only approved cases can be filed");
        }
        newStatus = "filed";
    }
    const std::string updateSql =
        std::string("UPDATE sar_case SET status = $1,"
                    " fiu_reference = CASE WHEN $2 <> '' THEN $2"
                    "   ELSE fiu_reference END,"
                    " filed_at = CASE WHEN $1 = 'filed' THEN now()"
                    "   ELSE filed_at END,"
                    " updated_at = now() WHERE id = $3::uuid RETURNING ") +
        kCaseCols;
    auto rows = co_await tx->execSqlCoro(updateSql, newStatus, fiuReference,
                                         caseId);
    Json::Value out = caseToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.sar." + transition, "sar_case", caseId);
    rec.merchantId = fieldStr(before[0]["merchant_id"]);
    rec.ipAddress = ipAddress;
    rec.beforeState = beforeJson;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("sar_unavailable",
                                    "SAR service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> exportSarCase(const auth::IdentityCtx& ctx,
                                        const std::string& caseId,
                                        const std::string& ipAddress) {
    requireSarRole(ctx);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kCaseCols +
        " FROM sar_case WHERE id = $1::uuid FOR UPDATE";
    auto rows = co_await tx->execSqlCoro(selectSql, caseId);
    if (rows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("case_not_found", "SAR case not found");
    }
    Json::Value payload;
    payload["reportType"] = "SAR";
    payload["caseId"] = fieldStr(rows[0]["id"]);
    payload["generatedAt"] = utcNowIso();
    Json::Value subject;
    subject["name"] = fieldStr(rows[0]["subject_name"]);
    subject["reference"] = fieldStr(rows[0]["subject_ref"]);
    subject["merchantId"] = fieldStr(rows[0]["merchant_id"]);
    payload["subject"] = subject;
    payload["narrative"] = fieldStr(rows[0]["narrative"]);
    payload["status"] = fieldStr(rows[0]["status"]);
    payload["fiuReference"] = fieldStr(rows[0]["fiu_reference"]);

    const std::string alertId = fieldStr(rows[0]["alert_id"]);
    Json::Value alerts(Json::arrayValue);
    if (!alertId.empty()) {
        auto arows = co_await tx->execSqlCoro(
            "SELECT rule_code, severity, status, subject_type, subject_id,"
            " summary, details, created_at::text AS created_at"
            " FROM compliance_alert WHERE id = $1::uuid",
            alertId);
        for (const auto& a : arows) {
            Json::Value item;
            item["ruleCode"] = fieldStr(a["rule_code"]);
            item["severity"] = fieldStr(a["severity"]);
            item["status"] = fieldStr(a["status"]);
            item["subjectType"] = fieldStr(a["subject_type"]);
            item["subjectId"] = fieldStr(a["subject_id"]);
            item["summary"] = fieldStr(a["summary"]);
            item["details"] = a["details"].isNull()
                                  ? Json::Value(Json::objectValue)
                                  : a["details"].as<Json::Value>();
            item["createdAt"] = fieldStr(a["created_at"]);
            alerts.append(item);
        }
    }
    payload["alerts"] = alerts;

    const std::string hash = snapshotChecksum(payload);
    payload["payloadChecksum"] = hash;

    const int prevCount = rows[0]["export_count"].as<int>();
    auto updated = co_await tx->execSqlCoro(
        "UPDATE sar_case SET export_count = $1, last_export_hash = $2,"
        " updated_at = now() WHERE id = $3::uuid RETURNING id",
        prevCount + 1, hash, caseId);
    (void)updated;
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.sar.export", "sar_case", caseId);
    rec.merchantId = fieldStr(rows[0]["merchant_id"]);
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["exportCount"] = prevCount + 1;
    after["payloadChecksum"] = hash;
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("sar_unavailable",
                                    "SAR service unavailable");
    }
    co_return payload;
}

}  // namespace magmapay::compliance
