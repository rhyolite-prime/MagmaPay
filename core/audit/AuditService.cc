#include "AuditService.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>

namespace magmapay::audit {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

Json::Value rowToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = row["id"].as<int64_t>();
    j["actorType"] = fieldStr(row["actor_type"]);
    j["actorId"] = fieldStr(row["actor_id"]);
    j["actorEmail"] = fieldStr(row["actor_email"]);
    j["merchantId"] = row["merchant_id"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["merchant_id"]));
    j["action"] = fieldStr(row["action"]);
    j["entityType"] = fieldStr(row["entity_type"]);
    j["entityId"] = fieldStr(row["entity_id"]);
    j["beforeState"] = row["before_state"].isNull()
                           ? Json::Value(Json::objectValue)
                           : row["before_state"].as<Json::Value>();
    j["afterState"] = row["after_state"].isNull()
                          ? Json::Value(Json::objectValue)
                          : row["after_state"].as<Json::Value>();
    j["ipAddress"] = fieldStr(row["ip_address"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    return j;
}

}  // namespace

AuditRecord forIdentity(const auth::IdentityCtx& ctx,
                        const std::string& action,
                        const std::string& entityType,
                        const std::string& entityId) {
    AuditRecord rec;
    rec.actorType = ctx.subjectType.empty() ? "system" : ctx.subjectType;
    rec.actorId = ctx.subjectId;
    rec.actorEmail = ctx.email;
    rec.merchantId = ctx.merchantId;
    rec.action = action;
    rec.entityType = entityType;
    rec.entityId = entityId;
    return rec;
}

drogon::Task<void> record(const drogon::orm::DbClientPtr& db,
                          const AuditRecord& rec) {
    if (!db || rec.action.empty()) co_return;
    try {
        const std::string beforeJson = rec.beforeState.toStyledString();
        const std::string afterJson = rec.afterState.toStyledString();
        co_await db->execSqlCoro(
            "INSERT INTO audit_log (actor_type, actor_id, actor_email,"
            " merchant_id, action, entity_type, entity_id, before_state,"
            " after_state, ip_address)"
            " VALUES ($1, $2, $3,"
            " CASE WHEN $4 = '' THEN NULL ELSE $4::uuid END,"
            " $5, $6, $7, $8::jsonb, $9::jsonb, $10)",
            rec.actorType, rec.actorId, rec.actorEmail, rec.merchantId,
            rec.action, rec.entityType, rec.entityId, beforeJson, afterJson,
            rec.ipAddress);
    } catch (const std::exception& e) {
        // Best-effort when called outside a transaction. Inside a tx the
        // exception propagates to the caller's handler via execSqlCoro's
        // own failure path only if the INSERT itself is awaited there —
        // here we intentionally swallow AFTER logging so a malformed
        // audit payload can never block a validated money movement. The
        // row loss is visible in logs.
        LOG_ERROR << "audit record failed action=" << rec.action
                  << " entity=" << rec.entityType << "/" << rec.entityId
                  << ": " << e.what();
    }
}

drogon::Task<Json::Value> listAuditLog(const auth::IdentityCtx& ctx,
                                       AuditQuery query) {
    std::string merchantScope = query.merchantId;
    if (ctx.isMerchant()) {
        if (!merchantScope.empty() && merchantScope != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden", "Merchants can only view their own activity log");
        }
        merchantScope = ctx.merchantId;
    }
    if (query.limit < 1) query.limit = 1;
    if (query.limit > 200) query.limit = 200;
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("audit_unavailable",
                                    "Audit service unavailable");
    }
    // Empty-cursor sentinels: PG infers $n::bigint/$n::timestamptz param
    // types at bind time and rejects '' (same class fixed in Phase 5 lists).
    const std::string cursorTsBind =
        query.cursorTs.empty() ? std::string("infinity") : query.cursorTs;
    const int64_t cursorIdBind = query.cursorId.empty()
                                     ? int64_t{9223372036854775807LL}
                                     : std::stoll(query.cursorId);
    const std::string fromBind =
        query.from.empty() ? std::string("0001-01-01") : query.from;
    const std::string toBind =
        query.to.empty() ? std::string("9999-12-31") : query.to;
    auto rows = co_await db->execSqlCoro(
        "SELECT id, actor_type, actor_id, actor_email,"
        " merchant_id::text AS merchant_id, action, entity_type, entity_id,"
        " before_state, after_state, ip_address, created_at::text AS created_at"
        " FROM audit_log"
        " WHERE ($1 = '' OR merchant_id = $1::uuid)"
        " AND ($2 = '' OR action = $2)"
        " AND ($3 = '' OR entity_type = $3)"
        " AND ($4 = '' OR entity_id = $4)"
        " AND created_at >= $5::date AND created_at < $6::date + interval '1 day'"
        " AND ($7 = 'infinity' OR (created_at, id) < ($7::timestamptz, $8))"
        " ORDER BY created_at DESC, id DESC LIMIT $9",
        merchantScope, query.action, query.entityType, query.entityId,
        fromBind, toBind, cursorTsBind, cursorIdBind,
        static_cast<int64_t>(query.limit + 1));
    Json::Value items(Json::arrayValue);
    const bool hasMore = static_cast<int>(rows.size()) > query.limit;
    const int take = hasMore ? query.limit : static_cast<int>(rows.size());
    for (int i = 0; i < take; ++i) items.append(rowToJson(rows[i]));
    Json::Value out;
    out["items"] = items;
    if (hasMore && take > 0) {
        Json::Value cursor;
        cursor["createdAt"] = fieldStr(rows[take - 1]["created_at"]);
        cursor["id"] = std::to_string(rows[take - 1]["id"].as<int64_t>());
        out["nextCursor"] = cursor;
    } else {
        out["nextCursor"] = Json::nullValue;
    }
    co_return out;
}

}  // namespace magmapay::audit
