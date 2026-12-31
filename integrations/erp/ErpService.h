#pragma once

// ERP connections + sync/export execution (FR-11, Phase 7). The pure
// provider mapping lives in ErpAdapter.h; this service owns connection
// CRUD, windowed pull syncs, pushes to the ERP HTTP endpoint, and the
// one-shot export endpoint (JSON/CSV/GL) with sync-log audit.

#include "../../core/auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>
#include <vector>

namespace magmapay::erp {

struct ConnectionInput {
    std::string merchantId;  // resolved/scoped by the service
    std::string provider;
    std::string name;
    std::string baseUrl;
    std::string apiKeyRef;
    Json::Value fieldMapping;  // object {sourceField: erpField}
    std::string status;        // active | disabled
};

struct ConnectionPatch {
    std::string name;
    std::string baseUrl;
    std::string apiKeyRef;
    bool hasFieldMapping = false;
    Json::Value fieldMapping;
    std::string status;
};

struct ExportOutcome {
    std::string format;  // json | csv | gl
    std::string provider;
    Json::Value records;  // json format
    std::string text;     // csv/gl formats
    int64_t recordCount = 0;
};

drogon::Task<Json::Value> createConnection(const auth::IdentityCtx& ctx,
                                           ConnectionInput input,
                                           const std::string& ipAddress);
drogon::Task<Json::Value> listConnections(const auth::IdentityCtx& ctx,
                                          const std::string& merchantIdOverride);
drogon::Task<Json::Value> updateConnection(const auth::IdentityCtx& ctx,
                                           const std::string& connectionId,
                                           ConnectionPatch patch,
                                           const std::string& ipAddress);

// Pull: map succeeded inflow/payout transactions in [from, to] and log the
// sync. Returns the mapped records for the caller's ERP to consume.
drogon::Task<Json::Value> pullSync(const auth::IdentityCtx& ctx,
                                   const std::string& connectionId,
                                   const std::string& from,
                                   const std::string& to,
                                   const std::string& ipAddress);

// Push: map the same window and POST {provider, records, ...} to the
// connection's base_url. Logs success/failure either way.
drogon::Task<Json::Value> pushSync(const auth::IdentityCtx& ctx,
                                   const std::string& connectionId,
                                   const std::string& from,
                                   const std::string& to,
                                   const std::string& ipAddress);

// One-shot export. When connectionId is given its provider+mapping apply
// and an 'export' sync-log row is written; otherwise provider/format come
// from the caller (defaults generic/json).
drogon::Task<ExportOutcome> exportTransactions(const auth::IdentityCtx& ctx,
                                               const std::string& merchantIdOverride,
                                               const std::string& connectionId,
                                               const std::string& provider,
                                               const std::string& format,
                                               const std::string& from,
                                               const std::string& to);

}  // namespace magmapay::erp
