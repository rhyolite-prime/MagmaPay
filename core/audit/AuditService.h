#pragma once

#include "../auth/Identity.h"
#include <drogon/orm/DbClient.h>
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::audit {

// Immutable audit trail (FR-13.1): append-only rows for state-changing
// actions, written by services inside the caller's transaction where one
// exists (pass a tx-bound client) or standalone otherwise. The table is
// protected by a trigger — UPDATE/DELETE raise. Merchant-visible slice is
// enforced by listAuditLog's tenant scope (FR-13.4).
struct AuditRecord {
    std::string actorType = "system";  // platform_user|merchant_user|system|gateway|api_key
    std::string actorId;               // subject uuid ('' for system jobs)
    std::string actorEmail;
    std::string merchantId;            // owning merchant for tenant scoping ('' = platform-wide)
    std::string action;                // dotted, e.g. "settlement.policy.create"
    std::string entityType;            // e.g. "settlement_policy"
    std::string entityId;
    Json::Value beforeState = Json::Value(Json::objectValue);
    Json::Value afterState = Json::Value(Json::objectValue);
    std::string ipAddress;
};

AuditRecord forIdentity(const auth::IdentityCtx& ctx,
                        const std::string& action,
                        const std::string& entityType,
                        const std::string& entityId);

// Inserts one audit row using the given client (DbClient or Transaction —
// both convert to DbClientPtr). Never throws into the caller's flow: DB
// errors are logged, because an audit hiccup must not break money movement
// that has already been validated... except callers inside a transaction
// should pass the tx so the row commits atomically with the change.
drogon::Task<void> record(const drogon::orm::DbClientPtr& db,
                          const AuditRecord& rec);

struct AuditQuery {
    std::string merchantId;     // platform callers: filter; merchants: forced to own id
    std::string action;         // exact match
    std::string entityType;
    std::string entityId;
    std::string from;           // YYYY-MM-DD inclusive
    std::string to;             // YYYY-MM-DD inclusive
    int limit = 50;
    std::string cursorTs;       // created_at of last row (cursor page)
    std::string cursorId;       // audit_log.id of last row
};

// Tenant-scoped audit read (FR-9.7 system logs + platform oversight).
// Returns {items:[...], nextCursor:{createdAt,id}|null}, newest first.
drogon::Task<Json::Value> listAuditLog(const auth::IdentityCtx& ctx,
                                       AuditQuery query);

}  // namespace magmapay::audit
