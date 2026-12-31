#include "ScreeningService.h"
#include "ScreeningMatcher.h"
#include "../audit/AuditService.h"
#include "../auth/Crypto.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <cctype>
#include <sstream>

namespace magmapay::compliance {
namespace {

using drogon::orm::DbClientPtr;

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

DbClientPtr requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("db_unavailable",
                                    "Database not available");
    }
    return db;
}

void requireComplianceRole(const auth::IdentityCtx& ctx) {
    if (!ctx.isPlatform()) {
        throw ApiError::forbidden("forbidden",
                                  "Platform compliance role required");
    }
    if (ctx.role == "super_admin" || ctx.role == "operator" ||
        ctx.role == "compliance") {
        return;
    }
    throw ApiError::forbidden("forbidden",
                              "Platform compliance role required");
}

std::vector<std::string> splitCsv(const std::string& csv) {
    std::vector<std::string> out;
    std::stringstream ss(csv);
    std::string item;
    while (std::getline(ss, item, ',')) {
        // Trim ends and collapse internal whitespace runs.
        std::string t;
        bool lastSpace = true;
        for (char c : item) {
            if (std::isspace(static_cast<unsigned char>(c))) {
                if (!lastSpace) {
                    t += ' ';
                    lastSpace = true;
                }
            } else {
                t += c;
                lastSpace = false;
            }
        }
        if (!t.empty() && t.back() == ' ') t.pop_back();
        if (!t.empty()) out.push_back(t);
    }
    return out;
}

drogon::Task<std::vector<ScreeningEntry>> loadEntries(const DbClientPtr& db) {
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, source, entry_type, name, aliases, active"
        " FROM sanctions_entry WHERE active = true");
    std::vector<ScreeningEntry> entries;
    entries.reserve(rows.size());
    for (const auto& row : rows) {
        ScreeningEntry e;
        e.id = fieldStr(row["id"]);
        e.source = fieldStr(row["source"]);
        e.entryType = fieldStr(row["entry_type"]);
        e.name = fieldStr(row["name"]);
        e.aliases = splitCsv(fieldStr(row["aliases"]));
        e.active = true;
        entries.push_back(std::move(e));
    }
    co_return entries;
}

}  // namespace

drogon::Task<ScreeningOutcome> screenName(const DbClientPtr& db,
                                          const std::string& merchantId,
                                          const std::string& subjectKind,
                                          const std::string& subjectRef,
                                          const std::string& candidateName,
                                          const std::string& subjectId) {
    ScreeningOutcome out;
    const auto entries = co_await loadEntries(db);
    const ScreeningMatch match = screenCandidate(entries, candidateName);
    out.matched = match.matched;
    out.scoreBps = match.scoreBps;
    out.kind = match.kind;
    out.source = match.source;
    out.matchedName = match.matchedName;
    out.entryId = match.entryId;
    out.decision = !match.matched              ? "clear"
                   : match.kind == "pep" ? "flagged"
                                          : "blocked";

    const std::string merchantBind = merchantId;
    auto inserted = co_await db->execSqlCoro(
        "INSERT INTO compliance_screening_result (merchant_id, subject_kind,"
        " subject_ref, subject_id, entry_id, list_source, matched_name,"
        " match_kind, score_bps, decision)"
        " VALUES (CASE WHEN $1 = '' THEN NULL ELSE $1::uuid END, $2, $3, $4,"
        " CASE WHEN $5 = '' THEN NULL ELSE $5::uuid END, $6, $7, $8, $9, $10)"
        " RETURNING id::text AS id",
        merchantBind, subjectKind, subjectRef, subjectId, match.entryId,
        match.source, match.matchedName, match.kind,
        static_cast<int32_t>(match.scoreBps), out.decision);
    if (!inserted.empty()) out.resultId = fieldStr(inserted[0]["id"]);

    if (match.matched) {
        const std::string severity =
            out.decision == "blocked" ? "critical" : "high";
        const std::string ruleCode =
            out.decision == "blocked" ? "SCREENING_SANCTION" : "SCREENING_PEP";
        const std::string hashInput = candidateName + "|" + match.matchedName;
        const std::string dedupe =
            "screening:" + (merchantId.empty() ? std::string("-") : merchantId) +
            ":" + subjectKind + ":" +
            crypto::sha256Hex(hashInput).substr(0, 16);
        Json::Value details;
        details["candidateName"] = candidateName;
        details["matchedName"] = match.matchedName;
        details["source"] = match.source;
        details["scoreBps"] = match.scoreBps;
        details["screeningResultId"] = out.resultId;
        const std::string summary =
            (out.decision == "blocked" ? "Sanctions hit: " : "PEP hit: ") +
            candidateName + " matched " + match.source + " entry " +
            match.matchedName;
        co_await db->execSqlCoro(
            "INSERT INTO compliance_alert (merchant_id, rule_code, severity,"
            " status, subject_type, subject_id, summary, details, dedupe_key)"
            " VALUES (CASE WHEN $1 = '' THEN NULL ELSE $1::uuid END, $2, $3,"
            " 'open', $4, $5, $6, $7::jsonb, $8)"
            " ON CONFLICT (dedupe_key) WHERE dedupe_key <> '' AND status = 'open'"
            " DO NOTHING",
            merchantBind, ruleCode, severity, subjectKind, subjectId, summary,
            details.toStyledString(), dedupe);
    }
    co_return out;
}

drogon::Task<std::string> latestMerchantScreeningDecision(
    const DbClientPtr& db, const std::string& merchantId) {
    auto rows = co_await db->execSqlCoro(
        "SELECT decision FROM compliance_screening_result"
        " WHERE merchant_id = $1::uuid AND subject_kind = 'merchant'"
        " ORDER BY created_at DESC LIMIT 1",
        merchantId);
    if (rows.empty()) co_return std::string{};
    co_return fieldStr(rows[0]["decision"]);
}

// --- list administration -----------------------------------------------------

namespace {

Json::Value entryToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["source"] = fieldStr(row["source"]);
    j["entryType"] = fieldStr(row["entry_type"]);
    j["name"] = fieldStr(row["name"]);
    j["aliases"] = fieldStr(row["aliases"]);
    j["country"] = fieldStr(row["country"]);
    j["active"] = row["active"].as<bool>();
    j["createdAt"] = fieldStr(row["created_at"]);
    return j;
}

}  // namespace

drogon::Task<Json::Value> listSanctionsEntries(const auth::IdentityCtx& ctx,
                                               bool activeOnly) {
    requireComplianceRole(ctx);
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        std::string("SELECT id::text AS id, source, entry_type, name, aliases,"
                    " country, active, created_at::text AS created_at"
                    " FROM sanctions_entry WHERE ($1 = false OR active = true)"
                    " ORDER BY source, name LIMIT 500"),
        activeOnly);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(entryToJson(row));
    co_return out;
}

drogon::Task<Json::Value> addSanctionsEntry(const auth::IdentityCtx& ctx,
                                            const std::string& source,
                                            const std::string& entryTypeIn,
                                            const std::string& name,
                                            const std::string& aliasesCsv,
                                            const std::string& country,
                                            const std::string& ipAddress) {
    requireComplianceRole(ctx);
    const std::string entryType = entryTypeIn.empty() ? "individual" : entryTypeIn;
    if (entryType != "individual" && entryType != "entity") {
        throw ApiError::badRequest("invalid_entry_type",
                                   "entryType must be individual or entity");
    }
    if (source.empty() || name.empty()) {
        throw ApiError::badRequest("invalid_entry",
                                   "source and name are required");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto rows = co_await tx->execSqlCoro(
        "INSERT INTO sanctions_entry (source, entry_type, name, aliases,"
        " country) VALUES ($1, $2, $3, $4, $5)"
        " RETURNING id::text AS id, source, entry_type, name, aliases,"
        " country, active, created_at::text AS created_at",
        source, entryType, name, aliasesCsv, country);
    Json::Value out = entryToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.screening_list.add", "sanctions_entry",
        fieldStr(rows[0]["id"]));
    rec.ipAddress = ipAddress;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("screening_unavailable",
                                    "Screening list unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> setSanctionsEntryActive(const auth::IdentityCtx& ctx,
                                                  const std::string& entryId,
                                                  bool active,
                                                  const std::string& ipAddress) {
    requireComplianceRole(ctx);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto before = co_await tx->execSqlCoro(
        "SELECT id::text AS id, source, entry_type, name, aliases, country,"
        " active, created_at::text AS created_at FROM sanctions_entry"
        " WHERE id = $1::uuid FOR UPDATE",
        entryId);
    if (before.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("entry_not_found", "Screening entry not found");
    }
    auto rows = co_await tx->execSqlCoro(
        "UPDATE sanctions_entry SET active = $1 WHERE id = $2::uuid"
        " RETURNING id::text AS id, source, entry_type, name, aliases,"
        " country, active, created_at::text AS created_at",
        active, entryId);
    Json::Value out = entryToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "compliance.screening_list.update", "sanctions_entry", entryId);
    rec.ipAddress = ipAddress;
    rec.beforeState = entryToJson(before[0]);
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("screening_unavailable",
                                    "Screening list unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> runManualScreening(const auth::IdentityCtx& ctx,
                                             const std::string& merchantId,
                                             const std::string& subjectKind,
                                             const std::string& name,
                                             const std::string& subjectId) {
    requireComplianceRole(ctx);
    const std::string kind = subjectKind.empty() ? "merchant" : subjectKind;
    if (kind != "merchant" && kind != "beneficiary_name" &&
        kind != "payout_dest") {
        throw ApiError::badRequest("invalid_subject_kind",
                                   "Unknown screening subject kind");
    }
    if (name.empty()) {
        throw ApiError::badRequest("name_required", "name is required");
    }
    auto db = requireDb();
    const ScreeningOutcome outcome =
        co_await screenName(db, merchantId, kind, name, name, subjectId);
    Json::Value out;
    out["decision"] = outcome.decision;
    out["matched"] = outcome.matched;
    out["kind"] = outcome.kind;
    out["source"] = outcome.source;
    out["matchedName"] = outcome.matchedName;
    out["scoreBps"] = outcome.scoreBps;
    out["resultId"] = outcome.resultId;
    co_return out;
}

}  // namespace magmapay::compliance
