#include "ReturnsService.h"
#include "ReturnsCalc.h"
#include "../audit/AuditService.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <map>
#include <optional>
#include <sstream>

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

bool isReturnsOfficer(const auth::IdentityCtx& ctx) {
    return ctx.isPlatform() &&
           (ctx.role == "super_admin" || ctx.role == "operator" ||
            ctx.role == "compliance" || ctx.role == "finance_admin");
}

Json::Value parseJsonText(const std::string& text) {
    if (text.empty()) return Json::Value(Json::objectValue);
    Json::CharReaderBuilder builder;
    const std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    Json::Value out;
    if (!reader->parse(text.data(), text.data() + text.size(), &out,
                       nullptr)) {
        return Json::Value(Json::objectValue);
    }
    return out;
}

const char* kDefinitionCols =
    "id::text AS id, code, version, name, recipient, format, cadence,"
    " due_rule::text AS due_rule, field_mappings::text AS field_mappings,"
    " active, created_at::text AS created_at";

Json::Value definitionToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["code"] = fieldStr(row["code"]);
    j["version"] = row["version"].as<int64_t>();
    j["name"] = fieldStr(row["name"]);
    j["recipient"] = fieldStr(row["recipient"]);
    j["format"] = fieldStr(row["format"]);
    j["cadence"] = fieldStr(row["cadence"]);
    j["dueRule"] = parseJsonText(fieldStr(row["due_rule"]));
    j["fieldMappings"] = parseJsonText(fieldStr(row["field_mappings"]));
    j["active"] = row["active"].as<bool>();
    j["createdAt"] = fieldStr(row["created_at"]);
    return j;
}

const char* kReturnCols =
    "id::text AS id, definition_id::text AS definition_id,"
    " period_start::text AS period_start, period_end::text AS period_end,"
    " due_at::text AS due_at, status, checksum,"
    " prepared_by::text AS prepared_by, prepared_at::text AS prepared_at,"
    " checked_by::text AS checked_by, checked_at::text AS checked_at,"
    " submitted_by::text AS submitted_by,"
    " submitted_at::text AS submitted_at, acknowledgement_ref,"
    " acknowledged_at::text AS acknowledged_at, submission_note,"
    " created_at::text AS created_at, updated_at::text AS updated_at";

std::string nullableText(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

Json::Value returnToJson(const drogon::orm::Row& row, bool withSnapshot) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["definitionId"] = fieldStr(row["definition_id"]);
    j["definitionCode"] = fieldStr(row["definition_code"]);
    j["periodStart"] = fieldStr(row["period_start"]);
    j["periodEnd"] = fieldStr(row["period_end"]);
    j["dueAt"] = fieldStr(row["due_at"]);
    j["status"] = fieldStr(row["status"]);
    j["checksum"] = fieldStr(row["checksum"]);
    j["preparedBy"] = nullableText(row["prepared_by"]);
    j["preparedAt"] = nullableText(row["prepared_at"]);
    j["checkedBy"] = nullableText(row["checked_by"]);
    j["checkedAt"] = nullableText(row["checked_at"]);
    j["submittedBy"] = nullableText(row["submitted_by"]);
    j["submittedAt"] = nullableText(row["submitted_at"]);
    j["acknowledgementRef"] = fieldStr(row["acknowledgement_ref"]);
    j["acknowledgedAt"] = nullableText(row["acknowledged_at"]);
    j["submissionNote"] = fieldStr(row["submission_note"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    if (withSnapshot) {
        j["snapshot"] = row["snapshot"].isNull()
                             ? Json::nullValue
                             : row["snapshot"].as<Json::Value>();
    }
    return j;
}

const char* kReturnSelect =
    "SELECT r.id::text AS id, r.definition_id::text AS definition_id,"
    " d.code AS definition_code, r.period_start::text AS period_start,"
    " r.period_end::text AS period_end, r.due_at::text AS due_at,"
    " r.status, r.checksum, r.prepared_by::text AS prepared_by,"
    " r.prepared_at::text AS prepared_at,"
    " r.checked_by::text AS checked_by,"
    " r.checked_at::text AS checked_at,"
    " r.submitted_by::text AS submitted_by,"
    " r.submitted_at::text AS submitted_at, r.acknowledgement_ref,"
    " r.acknowledged_at::text AS acknowledged_at, r.submission_note,"
    " r.created_at::text AS created_at,"
    " r.updated_at::text AS updated_at, r.snapshot"
    " FROM regulatory_return r"
    " JOIN regulatory_return_definition d ON d.id = r.definition_id";

void flattenInto(const std::string& prefix, const Json::Value& v,
                 std::map<std::string, std::string>& flat,
                 std::ostringstream& arrayRows) {
    if (v.isObject()) {
        for (const auto& k : v.getMemberNames()) {
            flattenInto(prefix.empty() ? k : prefix + "." + k, v[k], flat,
                        arrayRows);
        }
    } else if (v.isArray()) {
        arrayRows << prefix << "," << v.size() << "\n";
    } else if (v.isString()) {
        flat[prefix] = v.asString();
    } else if (v.isIntegral()) {
        flat[prefix] = std::to_string(v.asInt64());
    } else if (v.isBool()) {
        flat[prefix] = v.asBool() ? "true" : "false";
    } else {
        flat[prefix] = "";
    }
}

std::string flattenToCsv(const Json::Value& snapshot) {
    std::ostringstream out;
    out << "field,value\n";
    std::map<std::string, std::string> flat;
    std::ostringstream arrayRows;
    flattenInto("", snapshot, flat, arrayRows);
    out << arrayRows.str();
    for (const auto& [k, val] : flat) {
        const bool needsQuote =
            val.find_first_of(",\"\n") != std::string::npos;
        out << k << ",";
        if (needsQuote) {
            out << "\"";
            for (char c : val) {
                if (c == '"') out << "\"\"";
                else out << c;
            }
            out << "\"";
        } else {
            out << val;
        }
        out << "\n";
    }
    return out.str();
}
}  // namespace

drogon::Task<Json::Value> listReturnDefinitions(
    const auth::IdentityCtx& ctx) {
    if (!isReturnsOfficer(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform returns role required");
    }
    auto db = requireDb();
    const std::string sql =
        std::string("SELECT ") + kDefinitionCols +
        " FROM regulatory_return_definition ORDER BY code, version DESC";
    auto rows = co_await db->execSqlCoro(sql);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(definitionToJson(row));
    co_return out;
}

drogon::Task<Json::Value> createReturnDefinition(
    const auth::IdentityCtx& ctx, const std::string& code, int64_t version,
    const std::string& name, const std::string& recipient,
    const std::string& format, const std::string& cadence,
    const Json::Value& dueRule, const Json::Value& fieldMappings,
    const std::string& ipAddress) {
    if (!isReturnsOfficer(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform returns role required");
    }
    if (code.empty() || name.empty()) {
        throw ApiError::badRequest("invalid_definition",
                                   "code and name are required");
    }
    if (format != "json" && format != "csv") {
        throw ApiError::badRequest("invalid_format",
                                   "format must be json or csv");
    }
    if (cadence != "daily" && cadence != "weekly" && cadence != "monthly" &&
        cadence != "quarterly" && cadence != "annual") {
        throw ApiError::badRequest(
            "invalid_cadence",
            "cadence must be daily|weekly|monthly|quarterly|annual");
    }
    const int64_t ver = version > 0 ? version : 1;
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string insertSql =
        std::string("INSERT INTO regulatory_return_definition (code,"
                    " version, name, recipient, format, cadence, due_rule,"
                    " field_mappings) VALUES ($1, $2, $3, $4, $5, $6,"
                    " $7::jsonb, $8::jsonb) RETURNING ") +
        kDefinitionCols;
    std::optional<drogon::orm::Result> rowsOpt;
    bool conflict = false;
    try {
        rowsOpt = co_await tx->execSqlCoro(
            insertSql, code, static_cast<int32_t>(ver), name, recipient,
            format, cadence, dueRule.toStyledString(),
            fieldMappings.toStyledString());
    } catch (const std::exception& e) {
        const std::string msg = e.what();
        if (msg.find("duplicate key") != std::string::npos ||
            msg.find("unique") != std::string::npos) {
            conflict = true;
        } else {
            throw;
        }
    }
    if (conflict) {
        if (tx) tx->rollback();
        throw ApiError::conflict(
            "definition_exists",
            "A definition with this code and version already exists");
    }
    const auto& rows = *rowsOpt;
    Json::Value out = definitionToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.return_definition.create",
        "regulatory_return_definition", fieldStr(rows[0]["id"]));
    rec.ipAddress = ipAddress;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("returns_unavailable",
                                    "Returns service unavailable");
    }
    co_return out;
}

drogon::Task<void> addTypeAggregate(
    const drogon::orm::DbClientPtr& db, const std::string& type,
    const std::string& label, const std::string& periodStart,
    const std::string& periodEnd, Json::Value& snapshot) {
    auto rows = co_await db->execSqlCoro(
        "SELECT count(*) AS c,"
        " COALESCE(SUM(amount_minor),0)::bigint AS amt,"
        " COALESCE(SUM(fee_minor),0)::bigint AS fee"
        " FROM \"transaction\" WHERE type = $1"
        " AND status = 'succeeded'"
        " AND created_at >= $2::date"
        " AND created_at < $3::date + interval '1 day'",
        type, periodStart, periodEnd);
    Json::Value item;
    item["count"] = rows[0]["c"].as<int64_t>();
    item["amountMinor"] = rows[0]["amt"].as<int64_t>();
    item["feeMinor"] = rows[0]["fee"].as<int64_t>();
    snapshot[label] = item;
}

drogon::Task<Json::Value> generateReturn(const auth::IdentityCtx& ctx,
                                         const std::string& definitionId,
                                         const std::string& periodStart,
                                         const std::string& periodEnd,
                                         const std::string& ipAddress) {
    if (!isReturnsOfficer(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform returns role required");
    }
    int64_t startDays = 0, endDays = 0;
    if (!parseIsoDate(periodStart, startDays) ||
        !parseIsoDate(periodEnd, endDays) || endDays < startDays) {
        throw ApiError::badRequest("invalid_period",
                                   "periodStart/periodEnd must be YYYY-MM-DD "
                                   "with start <= end");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto defs = co_await tx->execSqlCoro(
        std::string("SELECT ") + kDefinitionCols +
        " FROM regulatory_return_definition WHERE id = $1::uuid",
        definitionId);
    if (defs.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("definition_not_found",
                                 "Return definition not found");
    }
    const Json::Value def = definitionToJson(defs[0]);
    const std::string cadence = def["cadence"].asString();
    const Json::Value dueRule = def["dueRule"];
    const std::string dueDate =
        dueDateFor(cadence, dueRule, periodStart, periodEnd);

    auto existing = co_await tx->execSqlCoro(
        "SELECT id FROM regulatory_return WHERE definition_id = $1::uuid"
        " AND period_start = $2::date AND period_end = $3::date",
        definitionId, periodStart, periodEnd);
    if (!existing.empty()) {
        if (tx) tx->rollback();
        throw ApiError::conflict(
            "return_exists",
            "A return already exists for this definition and period");
    }

    // --- snapshot metrics over [periodStart, periodEnd + 1 day) -----------
    Json::Value snapshot;
    snapshot["definitionCode"] = def["code"];
    snapshot["definitionVersion"] = def["version"];
    snapshot["periodStart"] = periodStart;
    snapshot["periodEnd"] = periodEnd;
    snapshot["dueDate"] = dueDate;
    auto todayRows = co_await tx->execSqlCoro(
        "SELECT to_char(now() AT TIME ZONE 'UTC',"
        " 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') AS now_iso");
    snapshot["generatedAt"] = fieldStr(todayRows[0]["now_iso"]);

    const std::string window =
        "created_at >= $1::date AND created_at < $2::date + interval '1 day'";

    co_await addTypeAggregate(tx, "inflow", "inflows", periodStart,
                            periodEnd, snapshot);
    co_await addTypeAggregate(tx, "payout", "payouts", periodStart,
                            periodEnd, snapshot);
    co_await addTypeAggregate(tx, "transfer", "transfers", periodStart,
                            periodEnd, snapshot);

    auto merchants = co_await tx->execSqlCoro(
        "SELECT count(*) FILTER (WHERE status = 'active') AS active_all,"
        " count(*) FILTER (WHERE " +
        window +
        ") AS created_in_period FROM merchant",
        periodStart, periodEnd);
    Json::Value merchantStats;
    merchantStats["activeMerchants"] =
        merchants[0]["active_all"].as<int64_t>();
    merchantStats["createdInPeriod"] =
        merchants[0]["created_in_period"].as<int64_t>();
    snapshot["merchants"] = merchantStats;

    const std::string releasedWindow =
        "released_at >= $1::date AND released_at < $2::date + interval '1 day'";
    auto settled = co_await tx->execSqlCoro(
        "SELECT count(*) AS batches,"
        " COALESCE(SUM(net_minor),0)::bigint AS net"
        " FROM settlement_batch WHERE status = 'released' AND " +
        releasedWindow,
        periodStart, periodEnd);
    Json::Value settlementStats;
    settlementStats["batchesReleased"] = settled[0]["batches"].as<int64_t>();
    settlementStats["netReleasedMinor"] = settled[0]["net"].as<int64_t>();
    snapshot["settlements"] = settlementStats;

    auto floatRows = co_await tx->execSqlCoro(
        "SELECT currency, COALESCE(SUM(balance_minor),0)::bigint AS bal"
        " FROM safeguarding_account GROUP BY currency ORDER BY currency");
    Json::Value floats(Json::objectValue);
    for (const auto& r : floatRows) {
        floats[fieldStr(r["currency"])] = r["bal"].as<int64_t>();
    }
    Json::Value safeguarding;
    safeguarding["accountBalancesMinor"] = floats;
    snapshot["safeguarding"] = safeguarding;

    auto comp = co_await tx->execSqlCoro(
        "SELECT"
        " (SELECT count(*) FROM compliance_alert WHERE status = 'open') AS open_alerts,"
        " (SELECT count(*) FROM sar_case WHERE status = 'filed'"
        "   AND filed_at >= $1::date"
        "   AND filed_at < $2::date + interval '1 day') AS sars_filed"
        " ",
        periodStart, periodEnd);
    Json::Value complianceStats;
    complianceStats["openAlerts"] = comp[0]["open_alerts"].as<int64_t>();
    complianceStats["sarsFiledInPeriod"] = comp[0]["sars_filed"].as<int64_t>();
    snapshot["compliance"] = complianceStats;

    // Apply definition field mappings (logical -> renamed keys) at the
    // top level: mapping {"inflows": "collections"} renames the key.
    const Json::Value mappings = def["fieldMappings"];
    if (mappings.isObject()) {
        for (const auto& logical : mappings.getMemberNames()) {
            const Json::Value& rename = mappings[logical];
            if (rename.isString() && snapshot.isMember(logical)) {
                snapshot[rename.asString()] = snapshot[logical];
                snapshot.removeMember(logical);
            }
        }
    }

    const std::string checksum = snapshotChecksum(snapshot);
    const std::string insertSql =
        std::string("INSERT INTO regulatory_return (definition_id,"
                    " period_start, period_end, due_at, status, snapshot,"
                    " checksum, prepared_by, prepared_at)"
                    " VALUES ($1::uuid, $2::date, $3::date,"
                    " ($4::date + interval '1 day' - interval '1 second'),"
                    " 'prepared', $5::jsonb, $6, $7::uuid, now())"
                    " RETURNING ") +
        kReturnCols;
    auto rows = co_await tx->execSqlCoro(
        insertSql, definitionId, periodStart, periodEnd, dueDate,
        snapshot.toStyledString(), checksum, ctx.subjectId);
    const std::string newId = fieldStr(rows[0]["id"]);
    auto full = co_await tx->execSqlCoro(
        std::string(kReturnSelect) + " WHERE r.id = $1::uuid", newId);
    Json::Value out = returnToJson(full[0], false);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.return.generate", "regulatory_return", newId);
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["status"] = "prepared";
    after["checksum"] = checksum;
    after["periodStart"] = periodStart;
    after["periodEnd"] = periodEnd;
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("returns_unavailable",
                                    "Returns service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> listReturns(const auth::IdentityCtx& ctx,
                                      const std::string& status,
                                      bool overdueOnly) {
    if (!isReturnsOfficer(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform returns role required");
    }
    auto db = requireDb();
    const std::string sql = std::string(kReturnSelect) +
        " WHERE ($1 = '' OR r.status = $1)"
        " AND ($2 = false OR (r.due_at < now() AND r.status IN"
        "   ('draft','prepared','checked','submitted')))"
        " ORDER BY r.due_at, r.created_at DESC LIMIT 200";
    auto rows = co_await db->execSqlCoro(sql, status, overdueOnly);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(returnToJson(row, false));
    co_return out;
}

drogon::Task<Json::Value> getReturn(const auth::IdentityCtx& ctx,
                                    const std::string& returnId) {
    if (!isReturnsOfficer(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform returns role required");
    }
    auto db = requireDb();
    const std::string sql =
        std::string(kReturnSelect) + " WHERE r.id = $1::uuid";
    auto rows = co_await db->execSqlCoro(sql, returnId);
    if (rows.empty()) {
        throw ApiError::notFound("return_not_found", "Return not found");
    }
    co_return returnToJson(rows[0], true);
}

drogon::Task<Json::Value> transitionReturn(const auth::IdentityCtx& ctx,
                                           const std::string& returnId,
                                           const std::string& action,
                                           const std::string& reference,
                                           const std::string& note,
                                           const std::string& ipAddress) {
    if (!isReturnsOfficer(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform returns role required");
    }
    if (action != "check" && action != "submit" && action != "acknowledge" &&
        action != "reject") {
        throw ApiError::badRequest(
            "invalid_action",
            "action must be check, submit, acknowledge or reject");
    }
    if (action == "acknowledge" && reference.empty()) {
        throw ApiError::badRequest(
            "acknowledgement_ref_required",
            "An acknowledgement reference is required");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string(kReturnSelect) + " WHERE r.id = $1::uuid FOR UPDATE OF r";
    auto before = co_await tx->execSqlCoro(selectSql, returnId);
    if (before.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("return_not_found", "Return not found");
    }
    const Json::Value beforeJson = returnToJson(before[0], false);
    const std::string status = fieldStr(before[0]["status"]);
    const std::string preparedBy = fieldStr(before[0]["prepared_by"]);

    std::string newStatus;
    if (action == "check") {
        if (status != "prepared") {
            if (tx) tx->rollback();
            throw ApiError::conflict("invalid_transition",
                                     "Only prepared returns can be checked");
        }
        if (!preparedBy.empty() && preparedBy == ctx.subjectId) {
            if (tx) tx->rollback();
            throw ApiError::conflict(
                "maker_checker_same_user",
                "The checker must differ from the preparer");
        }
        newStatus = "checked";
    } else if (action == "submit") {
        if (status != "checked") {
            if (tx) tx->rollback();
            throw ApiError::conflict("invalid_transition",
                                     "Only checked returns can be submitted");
        }
        newStatus = "submitted";
    } else if (action == "acknowledge") {
        if (status != "submitted") {
            if (tx) tx->rollback();
            throw ApiError::conflict(
                "invalid_transition",
                "Only submitted returns can be acknowledged");
        }
        newStatus = "acknowledged";
    } else {
        if (status != "submitted") {
            if (tx) tx->rollback();
            throw ApiError::conflict("invalid_transition",
                                     "Only submitted returns can be rejected");
        }
        newStatus = "rejected";
    }

    const std::string updateSql =
        "UPDATE regulatory_return SET status = $1,"
        " checked_by = CASE WHEN $1 = 'checked' THEN $2::uuid ELSE checked_by END,"
        " checked_at = CASE WHEN $1 = 'checked' THEN now() ELSE checked_at END,"
        " submitted_by = CASE WHEN $1 = 'submitted' THEN $2::uuid ELSE submitted_by END,"
        " submitted_at = CASE WHEN $1 = 'submitted' THEN now() ELSE submitted_at END,"
        " acknowledgement_ref = CASE WHEN $3 <> '' THEN $3 ELSE acknowledgement_ref END,"
        " acknowledged_at = CASE WHEN $1 IN ('acknowledged','rejected') THEN now()"
        "   ELSE acknowledged_at END,"
        " submission_note = CASE WHEN $4 <> '' THEN $4 ELSE submission_note END,"
        " updated_at = now() WHERE id = $5::uuid"
        " RETURNING " +
        std::string(kReturnCols);
    co_await tx->execSqlCoro(updateSql, newStatus, ctx.subjectId,
                              reference, note, returnId);
    auto full = co_await tx->execSqlCoro(
        std::string(kReturnSelect) + " WHERE r.id = $1::uuid", returnId);
    Json::Value out = returnToJson(full[0], false);
    auto rows = full;
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.return." + action, "regulatory_return", returnId);
    rec.ipAddress = ipAddress;
    rec.beforeState = beforeJson;
    Json::Value after;
    after["status"] = newStatus;
    after["checksum"] = fieldStr(rows[0]["checksum"]);
    if (!reference.empty()) after["acknowledgementRef"] = reference;
    rec.afterState = after;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("returns_unavailable",
                                    "Returns service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> exportReturn(const auth::IdentityCtx& ctx,
                                       const std::string& returnId) {
    if (!isReturnsOfficer(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform returns role required");
    }
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        std::string(kReturnSelect) +
        " WHERE r.id = $1::uuid",
        returnId);
    if (rows.empty()) {
        throw ApiError::notFound("return_not_found", "Return not found");
    }
    if (rows[0]["snapshot"].isNull()) {
        throw ApiError::conflict("return_not_prepared",
                                 "Return has no snapshot to export");
    }
    auto defRows = co_await db->execSqlCoro(
        std::string("SELECT ") + kDefinitionCols +
        " FROM regulatory_return_definition WHERE id = $1::uuid",
        fieldStr(rows[0]["definition_id"]));
    const Json::Value snapshot = rows[0]["snapshot"].as<Json::Value>();
    const std::string format =
        defRows.empty() ? std::string("json") : fieldStr(defRows[0]["format"]);
    Json::Value out;
    out["returnId"] = returnId;
    out["definitionCode"] = fieldStr(rows[0]["definition_code"]);
    out["checksum"] = fieldStr(rows[0]["checksum"]);
    out["format"] = format;
    if (format == "csv") {
        out["csv"] = flattenToCsv(snapshot);
    } else {
        out["snapshot"] = snapshot;
    }
    co_return out;
}

}  // namespace magmapay::compliance
