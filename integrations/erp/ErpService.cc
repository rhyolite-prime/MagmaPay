#include "ErpService.h"
#include "../../core/audit/AuditService.h"
#include "../../core/db/TransactionUtil.h"
#include "../../core/http/ServiceError.h"
#include "../../gateways/GatewayTypes.h"
#include "../../gateways/ProviderHttp.h"
#include "ErpAdapter.h"
#include <drogon/drogon.h>

namespace magmapay::erp {
namespace {

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("erp_unavailable",
                                    "ERP service unavailable");
    }
    return db;
}

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() &&
           s.compare(0, prefix.size(), prefix) == 0;
}

bool validDate(const std::string& s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (i == 4 || i == 7) continue;
        if (s[i] < '0' || s[i] > '9') return false;
    }
    const int year = std::stoi(s.substr(0, 4));
    const int month = std::stoi(s.substr(5, 2));
    const int day = std::stoi(s.substr(8, 2));
    if (month < 1 || month > 12 || day < 1) return false;
    static const int kDays[] = {31, 28, 31, 30, 31, 30,
                                31, 31, 30, 31, 30, 31};
    int maxDay = kDays[month - 1];
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0))
        maxDay = 29;
    return day <= maxDay;
}

void checkedWindow(const std::string& from, const std::string& to) {
    if (!validDate(from) || !validDate(to)) {
        throw ApiError::badRequest("invalid_date_range",
                                   "from/to must be YYYY-MM-DD dates");
    }
    if (from > to) {
        throw ApiError::badRequest("invalid_date_range",
                                   "from must be on or before to");
    }
}

std::string merchantScopeOf(const auth::IdentityCtx& ctx,
                            const std::string& overrideId) {
    if (ctx.isMerchant()) {
        if (!overrideId.empty() && overrideId != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden", "Merchants can only manage their own ERP data");
        }
        return ctx.merchantId;
    }
    return overrideId;
}

void requireErpRole(const auth::IdentityCtx& ctx, bool mutate) {
    // API-key actors: scopes were already enforced by RbacFilter.
    if (ctx.isApiKey()) return;
    if (ctx.isPlatform()) {
        if (ctx.role == "super_admin" || ctx.role == "operator" ||
            ctx.role == "finance_admin")
            return;
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    if (ctx.isMerchant()) {
        if (ctx.role == "admin" || ctx.role == "finance") return;
        if (!mutate && (ctx.role == "developer" || ctx.role == "staff"))
            return;
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    throw ApiError::forbidden("forbidden",
                              "Insufficient role for this operation");
}

const char* kConnectionCols =
    "id::text AS id, merchant_id::text AS merchant_id, provider, name,"
    " base_url, api_key_ref, field_mapping::text AS field_mapping, status,"
    " last_sync_at::text AS last_sync_at, created_at::text AS created_at,"
    " updated_at::text AS updated_at";

Json::Value parseJsonText(const std::string& text) {
    Json::Value parsed(Json::objectValue);
    if (text.empty()) return parsed;
    Json::CharReaderBuilder builder;
    const std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    if (!reader->parse(text.data(), text.data() + text.size(), &parsed,
                       nullptr) ||
        !parsed.isObject()) {
        return Json::Value(Json::objectValue);
    }
    return parsed;
}

Json::Value connectionToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["provider"] = fieldStr(row["provider"]);
    j["name"] = fieldStr(row["name"]);
    j["baseUrl"] = fieldStr(row["base_url"]);
    j["apiKeyRef"] = fieldStr(row["api_key_ref"]);
    j["fieldMapping"] = parseJsonText(fieldStr(row["field_mapping"]));
    j["status"] = fieldStr(row["status"]);
    j["lastSyncAt"] = row["last_sync_at"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["last_sync_at"]));
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    return j;
}

struct Connection {
    std::string id;
    std::string merchantId;
    std::string provider;
    std::string baseUrl;
    Json::Value fieldMapping;
    std::string status;
};

Connection connectionFromRow(const drogon::orm::Row& row) {
    Connection c;
    c.id = fieldStr(row["id"]);
    c.merchantId = fieldStr(row["merchant_id"]);
    c.provider = fieldStr(row["provider"]);
    c.baseUrl = fieldStr(row["base_url"]);
    c.fieldMapping = parseJsonText(fieldStr(row["field_mapping"]));
    c.status = fieldStr(row["status"]);
    return c;
}

drogon::Task<Connection> loadConnection(const drogon::orm::DbClientPtr& db,
                                        const auth::IdentityCtx& ctx,
                                        const std::string& connectionId) {
    const std::string sql =
        std::string("SELECT ") + kConnectionCols +
        " FROM erp_connection WHERE id = $1::uuid";
    auto rows = co_await db->execSqlCoro(sql, connectionId);
    if (rows.empty()) {
        throw ApiError::notFound("erp_connection_not_found",
                                 "ERP connection not found");
    }
    Connection c = connectionFromRow(rows[0]);
    if (ctx.isMerchant() && ctx.merchantId != c.merchantId) {
        throw ApiError::forbidden("forbidden",
                                  "Merchants can only use their own connections");
    }
    co_return c;
}

drogon::Task<std::vector<ErpTxn>> loadWindowTxns(
    const drogon::orm::DbClientPtr& db, const std::string& merchantId,
    const std::string& from, const std::string& to) {
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, type, status, amount_minor, fee_minor,"
        " currency, COALESCE(external_ref,'') AS external_ref,"
        " COALESCE(customer_ref,'') AS customer_ref,"
        " COALESCE(rail_id,'') AS rail_id,"
        " created_at::date::text AS date"
        " FROM \"transaction\""
        " WHERE merchant_id = $1::uuid AND type IN ('inflow', 'payout')"
        " AND status = 'succeeded'"
        " AND created_at >= $2::date AND created_at < $3::date + interval '1 day'"
        " ORDER BY created_at, id LIMIT 5000",
        merchantId, from, to);
    std::vector<ErpTxn> out;
    for (const auto& row : rows) {
        ErpTxn txn;
        txn.id = fieldStr(row["id"]);
        txn.type = fieldStr(row["type"]);
        txn.status = fieldStr(row["status"]);
        txn.amountMinor = row["amount_minor"].as<int64_t>();
        txn.feeMinor = row["fee_minor"].as<int64_t>();
        txn.currency = fieldStr(row["currency"]);
        txn.externalRef = fieldStr(row["external_ref"]);
        txn.customerRef = fieldStr(row["customer_ref"]);
        txn.railId = fieldStr(row["rail_id"]);
        txn.merchantId = merchantId;
        txn.date = fieldStr(row["date"]);
        out.push_back(std::move(txn));
    }
    co_return out;
}

drogon::Task<void> logSync(const drogon::orm::DbClientPtr& db,
                           const Connection& conn, const std::string& kind,
                           const std::string& from, const std::string& to,
                           int32_t recordCount, const std::string& status,
                           const std::string& error) {
    try {
        co_await db->execSqlCoro(
            "INSERT INTO erp_sync_log (connection_id, merchant_id, kind,"
            " window_from, window_to, record_count, status, error_message)"
            " VALUES ($1::uuid, $2::uuid, $3, $4::date, $5::date, $6, $7,"
            " $8)",
            conn.id, conn.merchantId, kind, from, to, recordCount, status,
            error);
        if (status == "success") {
            co_await db->execSqlCoro(
                "UPDATE erp_connection SET last_sync_at = now(),"
                " updated_at = now() WHERE id = $1::uuid",
                conn.id);
        }
    } catch (const std::exception& e) {
        LOG_WARN << "erp sync log failed: " << e.what();
    }
}

}  // namespace

// --- connections ---------------------------------------------------------------

drogon::Task<Json::Value> createConnection(const auth::IdentityCtx& ctx,
                                           ConnectionInput input,
                                           const std::string& ipAddress) {
    requireErpRole(ctx, true);
    const std::string merchantId = merchantScopeOf(ctx, input.merchantId);
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required");
    }
    if (!validErpProvider(input.provider)) {
        throw ApiError::badRequest(
            "invalid_provider",
            "provider must be generic, odoo, quickbooks or sage");
    }
    if (input.name.empty() || input.name.size() > 80) {
        throw ApiError::badRequest("invalid_name",
                                   "A connection name is required");
    }
    if (!input.baseUrl.empty() &&
        !startsWith(input.baseUrl, "http://") &&
        !startsWith(input.baseUrl, "https://")) {
        throw ApiError::badRequest("invalid_base_url",
                                   "baseUrl must be an http(s) URL");
    }
    Json::Value mapping =
        input.fieldMapping.isObject() ? input.fieldMapping
                                      : Json::Value(Json::objectValue);
    Json::StreamWriterBuilder writer;
    writer["indentation"] = "";
    const std::string mappingText = Json::writeString(writer, mapping);
    const std::string status =
        input.status.empty() ? "active" : input.status;
    if (status != "active" && status != "disabled") {
        throw ApiError::badRequest("invalid_status",
                                   "status must be active or disabled");
    }

    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string insertSql =
        std::string("INSERT INTO erp_connection (merchant_id, provider,"
                    " name, base_url, api_key_ref, field_mapping, status)"
                    " VALUES ($1::uuid, $2, $3, $4, $5, $6::jsonb, $7)"
                    " RETURNING ") +
        kConnectionCols;
    auto rows = co_await tx->execSqlCoro(
        insertSql, merchantId, input.provider, input.name, input.baseUrl,
        input.apiKeyRef, mappingText, status);
    Json::Value out = connectionToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "erp.connection.create", "erp_connection",
        fieldStr(rows[0]["id"]));
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    Json::Value after = out;
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("erp_unavailable",
                                    "ERP connection could not be created");
    }
    co_return out;
}

drogon::Task<Json::Value> listConnections(const auth::IdentityCtx& ctx,
                                          const std::string& merchantIdOverride) {
    requireErpRole(ctx, false);
    const std::string merchantId = merchantScopeOf(ctx, merchantIdOverride);
    auto db = requireDb();
    const std::string sql =
        std::string("SELECT ") + kConnectionCols +
        " FROM erp_connection"
        " WHERE ($1 = '' OR merchant_id = $1::uuid)"
        " ORDER BY created_at DESC LIMIT 100";
    auto rows = co_await db->execSqlCoro(sql, merchantId);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(connectionToJson(row));
    co_return out;
}

drogon::Task<Json::Value> updateConnection(const auth::IdentityCtx& ctx,
                                           const std::string& connectionId,
                                           ConnectionPatch patch,
                                           const std::string& ipAddress) {
    requireErpRole(ctx, true);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kConnectionCols +
        " FROM erp_connection WHERE id = $1::uuid FOR UPDATE";
    auto rows = co_await tx->execSqlCoro(selectSql, connectionId);
    if (rows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("erp_connection_not_found",
                                 "ERP connection not found");
    }
    const Json::Value before = connectionToJson(rows[0]);
    const std::string ownerMerchant = fieldStr(rows[0]["merchant_id"]);
    if (ctx.isMerchant() && ctx.merchantId != ownerMerchant) {
        if (tx) tx->rollback();
        throw ApiError::forbidden(
            "forbidden", "Merchants can only manage their own connections");
    }
    std::string name = fieldStr(rows[0]["name"]);
    std::string baseUrl = fieldStr(rows[0]["base_url"]);
    std::string apiKeyRef = fieldStr(rows[0]["api_key_ref"]);
    std::string status = fieldStr(rows[0]["status"]);
    std::string mappingText = fieldStr(rows[0]["field_mapping"]);
    if (!patch.name.empty()) name = patch.name;
    if (!patch.baseUrl.empty()) {
        if (!startsWith(patch.baseUrl, "http://") &&
            !startsWith(patch.baseUrl, "https://")) {
            if (tx) tx->rollback();
            throw ApiError::badRequest("invalid_base_url",
                                       "baseUrl must be an http(s) URL");
        }
        baseUrl = patch.baseUrl;
    }
    if (!patch.apiKeyRef.empty()) apiKeyRef = patch.apiKeyRef;
    if (!patch.status.empty()) {
        if (patch.status != "active" && patch.status != "disabled") {
            if (tx) tx->rollback();
            throw ApiError::badRequest("invalid_status",
                                       "status must be active or disabled");
        }
        status = patch.status;
    }
    if (patch.hasFieldMapping) {
        Json::Value mapping = patch.fieldMapping.isObject()
                                  ? patch.fieldMapping
                                  : Json::Value(Json::objectValue);
        Json::StreamWriterBuilder writer;
        writer["indentation"] = "";
        mappingText = Json::writeString(writer, mapping);
    }
    const std::string updateSql =
        std::string("UPDATE erp_connection SET name = $1, base_url = $2,"
                    " api_key_ref = $3, field_mapping = $4::jsonb,"
                    " status = $5, updated_at = now()"
                    " WHERE id = $6::uuid RETURNING ") +
        kConnectionCols;
    auto updated = co_await tx->execSqlCoro(updateSql, name, baseUrl,
                                            apiKeyRef, mappingText, status,
                                            connectionId);
    Json::Value out = connectionToJson(updated[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "erp.connection.update", "erp_connection", connectionId);
    rec.merchantId = ownerMerchant;
    rec.ipAddress = ipAddress;
    rec.beforeState = before;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("erp_unavailable",
                                    "ERP connection could not be updated");
    }
    co_return out;
}

// --- sync ------------------------------------------------------------------------

drogon::Task<Json::Value> pullSync(const auth::IdentityCtx& ctx,
                                   const std::string& connectionId,
                                   const std::string& from,
                                   const std::string& to,
                                   const std::string& ipAddress) {
    requireErpRole(ctx, true);
    checkedWindow(from, to);
    auto db = requireDb();
    const Connection conn = co_await loadConnection(db, ctx, connectionId);
    if (conn.status != "active") {
        throw ApiError::conflict("erp_connection_disabled",
                                 "ERP connection is disabled");
    }
    const auto txns =
        co_await loadWindowTxns(db, conn.merchantId, from, to);
    Json::Value records(Json::arrayValue);
    for (const auto& txn : txns) {
        records.append(mapTransaction(txn, conn.provider, conn.fieldMapping));
    }
    const int32_t count = static_cast<int32_t>(records.size());
    co_await logSync(db, conn, "pull", from, to, count, "success", "");
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "erp.sync.pull", "erp_connection", connectionId);
    rec.merchantId = conn.merchantId;
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["provider"] = conn.provider;
    after["from"] = from;
    after["to"] = to;
    after["recordCount"] = count;
    rec.afterState = after;
    co_await audit::record(db, rec);
    Json::Value out;
    out["connectionId"] = connectionId;
    out["provider"] = conn.provider;
    out["from"] = from;
    out["to"] = to;
    out["recordCount"] = count;
    out["records"] = records;
    co_return out;
}

drogon::Task<Json::Value> pushSync(const auth::IdentityCtx& ctx,
                                   const std::string& connectionId,
                                   const std::string& from,
                                   const std::string& to,
                                   const std::string& ipAddress) {
    requireErpRole(ctx, true);
    checkedWindow(from, to);
    auto db = requireDb();
    const Connection conn = co_await loadConnection(db, ctx, connectionId);
    if (conn.status != "active") {
        throw ApiError::conflict("erp_connection_disabled",
                                 "ERP connection is disabled");
    }
    if (conn.baseUrl.empty()) {
        throw ApiError::badRequest(
            "erp_base_url_missing",
            "This connection has no base URL to push to");
    }
    const auto txns =
        co_await loadWindowTxns(db, conn.merchantId, from, to);
    Json::Value records(Json::arrayValue);
    for (const auto& txn : txns) {
        records.append(mapTransaction(txn, conn.provider, conn.fieldMapping));
    }
    const int32_t count = static_cast<int32_t>(records.size());

    Json::Value body;
    body["provider"] = conn.provider;
    body["merchantId"] = conn.merchantId;
    body["window"] = [&] {
        Json::Value w;
        w["from"] = from;
        w["to"] = to;
        return w;
    }();
    body["recordCount"] = count;
    body["records"] = records;

    gateway::GatewayConfig cfg;
    cfg.id = "erp-" + conn.provider;
    cfg.type = conn.provider;
    cfg.base_url = conn.baseUrl;
    cfg.timeout_ms = 10000;
    std::vector<std::pair<std::string, std::string>> headers;
    if (!conn.fieldMapping.isNull()) {
        // Field mapping is applied locally above; nothing extra to send.
    }
    int statusCode = 0;
    std::string errorText;
    try {
        auto resp = co_await gateway::http::callJson(cfg, "POST", "", &body,
                                                     headers);
        statusCode = resp.status;
        if (statusCode < 200 || statusCode >= 300) {
            errorText = "ERP endpoint returned HTTP " +
                        std::to_string(statusCode);
        }
    } catch (const gateway::GatewayError& e) {
        errorText = e.what();
    }
    const bool success = errorText.empty();
    const std::string error =
        success ? std::string{}
                : (errorText.size() > 500 ? errorText.substr(0, 500)
                                          : errorText);
    co_await logSync(db, conn, "push", from, to, count,
                     success ? "success" : "failed", error);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, success ? "erp.sync.push" : "erp.sync.push_failed",
        "erp_connection", connectionId);
    rec.merchantId = conn.merchantId;
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["provider"] = conn.provider;
    after["from"] = from;
    after["to"] = to;
    after["recordCount"] = count;
    after["httpStatus"] = statusCode;
    after["error"] = error;
    rec.afterState = after;
    co_await audit::record(db, rec);
    if (!success) {
        throw ApiError::badGateway("erp_push_failed",
                                   "ERP push failed: " + error);
    }
    Json::Value out;
    out["connectionId"] = connectionId;
    out["provider"] = conn.provider;
    out["httpStatus"] = statusCode;
    out["recordCount"] = count;
    co_return out;
}

// --- export ----------------------------------------------------------------------

drogon::Task<ExportOutcome> exportTransactions(const auth::IdentityCtx& ctx,
                                               const std::string& merchantIdOverride,
                                               const std::string& connectionId,
                                               const std::string& providerIn,
                                               const std::string& formatIn,
                                               const std::string& from,
                                               const std::string& to) {
    requireErpRole(ctx, false);
    checkedWindow(from, to);
    const std::string merchantId = merchantScopeOf(ctx, merchantIdOverride);
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required");
    }
    std::string provider = providerIn.empty() ? "generic" : providerIn;
    std::string format = formatIn.empty() ? "json" : formatIn;
    if (!validErpProvider(provider)) {
        throw ApiError::badRequest(
            "invalid_provider",
            "provider must be generic, odoo, quickbooks or sage");
    }
    if (format != "json" && format != "csv" && format != "gl") {
        throw ApiError::badRequest("invalid_format",
                                   "format must be json, csv or gl");
    }

    auto db = requireDb();
    Json::Value mapping(Json::objectValue);
    Connection conn;
    bool hasConnection = false;
    if (!connectionId.empty()) {
        conn = co_await loadConnection(db, ctx, connectionId);
        provider = conn.provider;
        mapping = conn.fieldMapping;
        hasConnection = true;
    }
    const auto txns = co_await loadWindowTxns(db, merchantId, from, to);

    ExportOutcome out;
    out.format = format;
    out.provider = provider;
    out.recordCount = static_cast<int64_t>(txns.size());
    if (format == "gl") {
        out.text = glExportToCsv(txns, provider);
    } else {
        std::vector<Json::Value> records;
        for (const auto& txn : txns) {
            records.push_back(mapTransaction(txn, provider, mapping));
        }
        if (format == "csv") {
            out.text = recordsToCsv(records);
        } else {
            Json::Value arr(Json::arrayValue);
            for (const auto& r : records) arr.append(r);
            out.records = arr;
        }
    }
    if (hasConnection) {
        co_await logSync(db, conn, "export", from, to,
                         static_cast<int32_t>(txns.size()), "success", "");
    }
    co_return out;
}

}  // namespace magmapay::erp
