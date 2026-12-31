#include "ReconciliationService.h"
#include "../audit/AuditService.h"
#include "../auth/Crypto.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <sstream>

namespace magmapay::recon {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

bool validKind(const std::string& kind) {
    return kind == "collection" || kind == "payout" || kind == "topup" ||
           kind == "fee" || kind == "other";
}

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("recon_unavailable",
                                    "Reconciliation service unavailable");
    }
    return db;
}

void requireOperator(const auth::IdentityCtx& ctx) {
    if (ctx.isMerchant()) {
        throw ApiError::forbidden(
            "forbidden", "Reconciliation is a platform-operator function");
    }
}

// Matches one statement inside the caller's transaction. Returns counts.
struct MatchCounts {
    int matched = 0;
    int mismatched = 0;
    int unmatched = 0;
    int missing = 0;
    int topups = 0;
};

drogon::Task<MatchCounts> matchOne(const drogon::orm::DbClientPtr& tx,
                                   const std::string& statementId,
                                   const std::string& gatewayId,
                                   const std::string& periodStart,
                                   const std::string& periodEnd) {
    MatchCounts counts;
    auto lines = co_await tx->execSqlCoro(
        "SELECT id::text AS id, external_ref, kind, amount_minor, currency,"
        " COALESCE(occurred_at::text,'') AS occurred_at"
        " FROM rail_statement_line WHERE statement_id = $1::uuid"
        " AND match_status = 'unmatched' ORDER BY created_at, id",
        statementId);

    for (const auto& line : lines) {
        const std::string lineId = fieldStr(line["id"]);
        const std::string kind = fieldStr(line["kind"]);
        const std::string ref = fieldStr(line["external_ref"]);
        const int64_t railAmount = line["amount_minor"].as<int64_t>();
        const std::string railCurrency = fieldStr(line["currency"]);

        if (kind == "topup") {
            // FR-7.6: rail settled funds to our float pool. Credit the
            // rail_float safeguarding account. No ledger_entry is posted:
            // pool-level top-ups have no merchant/wallet attribution and
            // ledger_entry.merchant_id is NOT NULL (v1 limitation; the
            // float-account movement is covered by the ingest audit row).
            // Runs exactly once per line: matchOne only processes
            // 'unmatched' lines and flips the status in the same tx.
            auto floats = co_await tx->execSqlCoro(
                "SELECT id::text AS id FROM safeguarding_account"
                " WHERE account_type = 'rail_float' AND currency = $1"
                " AND status = 'active' ORDER BY created_at LIMIT 1",
                railCurrency);
            if (!floats.empty() && railAmount > 0) {
                const std::string floatId = fieldStr(floats[0]["id"]);
                co_await tx->execSqlCoro(
                    "UPDATE safeguarding_account"
                    " SET balance_minor = balance_minor + $1, updated_at = now()"
                    " WHERE id = $2::uuid",
                    railAmount, floatId);
            } else if (floats.empty()) {
                LOG_WARN << "recon topup " << ref
                         << ": no rail_float account for " << railCurrency;
            }
            co_await tx->execSqlCoro(
                "UPDATE rail_statement_line SET match_status = 'matched'"
                " WHERE id = $1::uuid",
                lineId);
            ++counts.matched;
            ++counts.topups;
            continue;
        }

        auto txns = co_await tx->execSqlCoro(
            "SELECT id::text AS id, merchant_id::text AS merchant_id,"
            " amount_minor, currency FROM \"transaction\""
            " WHERE rail_id = $1 AND external_ref = $2 LIMIT 1",
            gatewayId, ref);
        const bool found = !txns.empty();
        const int64_t internalAmount =
            found ? txns[0]["amount_minor"].as<int64_t>() : 0;
        const std::string internalCurrency =
            found ? fieldStr(txns[0]["currency"]) : std::string{};
        const LineClass cls = classifyLine(found, internalAmount,
                                           internalCurrency, railAmount,
                                           railCurrency);
        if (cls == LineClass::kMatched) {
            const std::string txnId = fieldStr(txns[0]["id"]);
            co_await tx->execSqlCoro(
                "UPDATE rail_statement_line SET match_status = 'matched',"
                " matched_transaction_id = $1::uuid WHERE id = $2::uuid",
                txnId, lineId);
            ++counts.matched;
        } else if (cls == LineClass::kMismatched) {
            const std::string txnId = fieldStr(txns[0]["id"]);
            const std::string merchantId = fieldStr(txns[0]["merchant_id"]);
            co_await tx->execSqlCoro(
                "UPDATE rail_statement_line SET match_status = 'mismatched',"
                " matched_transaction_id = $1::uuid WHERE id = $2::uuid",
                txnId, lineId);
            co_await tx->execSqlCoro(
                "INSERT INTO reconciliation_break (gateway_id, break_type,"
                " statement_id, statement_line_id, transaction_id, merchant_id,"
                " expected_minor, actual_minor, currency)"
                " VALUES ($1, 'amount_mismatch', $2::uuid, $3::uuid, $4::uuid,"
                " $5::uuid, $6, $7, $8) ON CONFLICT DO NOTHING",
                gatewayId, statementId, lineId, txnId, merchantId,
                internalAmount, railAmount, railCurrency);
            ++counts.mismatched;
        } else {  // kUnmatched (kSkipped never returned for live lines)
            co_await tx->execSqlCoro(
                "UPDATE rail_statement_line SET match_status = 'mismatched'"
                " WHERE id = $1::uuid",
                lineId);
            co_await tx->execSqlCoro(
                "INSERT INTO reconciliation_break (gateway_id, break_type,"
                " statement_id, statement_line_id, expected_minor,"
                " actual_minor, currency)"
                " VALUES ($1, 'unmatched_rail_line', $2::uuid, $3::uuid,"
                " NULL, $4, $5) ON CONFLICT DO NOTHING",
                gatewayId, statementId, lineId, railAmount, railCurrency);
            ++counts.unmatched;
        }
    }

    // Missing in statement: succeeded collections in the window whose rail
    // reference never appeared on any ingested line for this gateway.
    auto missing = co_await tx->execSqlCoro(
        "SELECT t.id::text AS id, t.merchant_id::text AS merchant_id,"
        " t.amount_minor, t.currency FROM \"transaction\" t"
        " WHERE t.rail_id = $1 AND t.type = 'inflow' AND t.status = 'succeeded'"
        " AND t.external_ref IS NOT NULL"
        " AND t.created_at >= $2::timestamptz AND t.created_at < $3::date + interval '1 day'"
        " AND NOT EXISTS (SELECT 1 FROM rail_statement_line l"
        "   WHERE l.gateway_id = $1 AND l.external_ref = t.external_ref)"
        " AND NOT EXISTS (SELECT 1 FROM reconciliation_break b"
        "   WHERE b.transaction_id = t.id AND b.break_type = 'missing_in_statement')"
        " ORDER BY t.created_at LIMIT 1000",
        gatewayId, periodStart, periodEnd);
    for (const auto& row : missing) {
        const std::string txnId = fieldStr(row["id"]);
        const std::string merchantId = fieldStr(row["merchant_id"]);
        co_await tx->execSqlCoro(
            "INSERT INTO reconciliation_break (gateway_id, break_type,"
            " statement_id, transaction_id, merchant_id, expected_minor,"
            " actual_minor, currency)"
            " VALUES ($1, 'missing_in_statement', $2::uuid, $3::uuid, $4::uuid,"
            " $5, NULL, $6) ON CONFLICT DO NOTHING",
            gatewayId, statementId, txnId, merchantId,
            row["amount_minor"].as<int64_t>(), fieldStr(row["currency"]));
        ++counts.missing;
    }

    // Refresh statement aggregates.
    auto agg = co_await tx->execSqlCoro(
        "SELECT count(*)::bigint AS total,"
        " count(*) FILTER (WHERE match_status = 'matched')::bigint AS matched"
        " FROM rail_statement_line WHERE statement_id = $1::uuid",
        statementId);
    const int64_t total = agg.empty() ? 0 : agg[0]["total"].as<int64_t>();
    const int64_t matchedN = agg.empty() ? 0 : agg[0]["matched"].as<int64_t>();
    const std::string newStatus =
        matchedN >= total ? "matched" : "partially_matched";
    co_await tx->execSqlCoro(
        "UPDATE rail_statement SET status = $1, matched_count = $2,"
        " updated_at = now() WHERE id = $3::uuid",
        newStatus, static_cast<int32_t>(matchedN), statementId);
    co_return counts;
}

Json::Value statementToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["gatewayId"] = fieldStr(row["gateway_id"]);
    j["periodStart"] = fieldStr(row["period_start"]);
    j["periodEnd"] = fieldStr(row["period_end"]);
    j["source"] = fieldStr(row["source"]);
    j["status"] = fieldStr(row["status"]);
    j["lineCount"] = row["line_count"].as<int>();
    j["matchedCount"] = row["matched_count"].as<int>();
    j["createdAt"] = fieldStr(row["created_at"]);
    return j;
}

}  // namespace

LineClass classifyLine(bool txnFound, int64_t internalMinor,
                       const std::string& internalCurrency,
                       int64_t railMinor, const std::string& railCurrency) {
    if (!txnFound) return LineClass::kUnmatched;
    if (internalMinor == railMinor && internalCurrency == railCurrency)
        return LineClass::kMatched;
    return LineClass::kMismatched;
}

drogon::Task<Json::Value> ingestStatement(const auth::IdentityCtx& ctx,
                                          IngestInput input,
                                          const std::string& ipAddress) {
    requireOperator(ctx);
    if (input.gatewayId.empty() || input.periodStart.empty() ||
        input.periodEnd.empty()) {
        throw ApiError::badRequest(
            "invalid_statement", "gatewayId, periodStart and periodEnd are required");
    }
    if (input.source != "api" && input.source != "file" &&
        input.source != "mock") {
        throw ApiError::badRequest("invalid_source",
                                   "source must be api, file or mock");
    }
    if (input.lines.size() > 5000) {
        throw ApiError::badRequest("statement_too_large",
                                   "At most 5000 lines per statement");
    }
    for (const auto& line : input.lines) {
        if (line.externalRef.empty()) {
            throw ApiError::badRequest("invalid_line",
                                       "Every line needs an externalRef");
        }
        if (!validKind(line.kind)) {
            throw ApiError::badRequest("invalid_line_kind",
                                       "Unknown line kind: " + line.kind);
        }
        if (line.amountMinor < 0) {
            throw ApiError::badRequest("invalid_line_amount",
                                       "Line amounts must be >= 0");
        }
    }
    auto db = requireDb();
    auto gateway = co_await db->execSqlCoro(
        "SELECT id FROM gateway WHERE id = $1", input.gatewayId);
    if (gateway.empty()) {
        throw ApiError::badRequest("gateway_not_found", "Gateway not found");
    }

    // Content hash over the canonical line set (dedupe/audit fingerprint).
    std::ostringstream canon;
    for (const auto& line : input.lines) {
        canon << line.externalRef << '|' << line.kind << '|'
              << line.amountMinor << '|' << line.currency << '\n';
    }
    const std::string contentHash = crypto::sha256Hex(canon.str());

    auto tx = co_await db->newTransactionCoro();
    auto stmtRows = co_await tx->execSqlCoro(
        "INSERT INTO rail_statement (gateway_id, period_start, period_end,"
        " source, created_by, content_hash)"
        " VALUES ($1, $2::timestamptz, $3::timestamptz, $4, $5, $6)"
        " RETURNING id::text",
        input.gatewayId, input.periodStart, input.periodEnd, input.source,
        ctx.subjectId, contentHash);
    const std::string statementId = fieldStr(stmtRows[0]["id"]);

    int inserted = 0;
    int duplicates = 0;
    for (const auto& line : input.lines) {
        const std::string occurredAt =
            line.occurredAt.empty() ? input.periodEnd : line.occurredAt;
        auto res = co_await tx->execSqlCoro(
            "INSERT INTO rail_statement_line (statement_id, gateway_id,"
            " external_ref, kind, amount_minor, currency, occurred_at)"
            " VALUES ($1::uuid, $2, $3, $4, $5, $6, $7::timestamptz)"
            " ON CONFLICT (gateway_id, external_ref) DO NOTHING",
            statementId, input.gatewayId, line.externalRef, line.kind,
            line.amountMinor, line.currency, occurredAt);
        if (res.affectedRows() == 1) ++inserted;
        else ++duplicates;
    }
    co_await tx->execSqlCoro(
        "UPDATE rail_statement SET line_count = $1 WHERE id = $2::uuid",
        static_cast<int32_t>(inserted), statementId);

    MatchCounts counts =
        co_await matchOne(tx, statementId, input.gatewayId,
                          input.periodStart, input.periodEnd);

    audit::AuditRecord rec = audit::forIdentity(
        ctx, "reconciliation.statement.ingest", "rail_statement", statementId);
    rec.ipAddress = ipAddress;
    Json::Value after;
    after["gatewayId"] = input.gatewayId;
    after["periodStart"] = input.periodStart;
    after["periodEnd"] = input.periodEnd;
    after["source"] = input.source;
    after["linesInserted"] = inserted;
    after["linesDuplicate"] = duplicates;
    after["matched"] = counts.matched;
    after["mismatched"] = counts.mismatched;
    after["unmatched"] = counts.unmatched;
    after["missing"] = counts.missing;
    after["contentHash"] = contentHash;
    rec.afterState = after;
    co_await audit::record(tx, rec);

    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("recon_unavailable",
                                    "Statement ingestion could not be committed");
    }

    auto fresh = co_await db->execSqlCoro(
        "SELECT id::text AS id, gateway_id, period_start::text AS period_start,"
        " period_end::text AS period_end, source, status, line_count,"
        " matched_count, created_at::text AS created_at"
        " FROM rail_statement WHERE id = $1::uuid",
        statementId);
    Json::Value out = statementToJson(fresh[0]);
    out["linesInserted"] = inserted;
    out["linesDuplicate"] = duplicates;
    out["matchSummary"] = after;
    co_return out;
}

drogon::Task<Json::Value> matchStatement(const auth::IdentityCtx& ctx,
                                         const std::string& statementId,
                                         const std::string& ipAddress) {
    requireOperator(ctx);
    auto db = requireDb();
    std::vector<std::string> targets;
    if (!statementId.empty()) {
        targets.push_back(statementId);
    } else {
        auto pending = co_await db->execSqlCoro(
            "SELECT id::text AS id FROM rail_statement"
            " WHERE status = 'ingested' ORDER BY created_at LIMIT 20");
        for (const auto& row : pending) targets.push_back(fieldStr(row["id"]));
    }

    Json::Value summary;
    summary["statementsProcessed"] = 0;
    summary["matched"] = 0;
    summary["mismatched"] = 0;
    summary["unmatched"] = 0;
    summary["missing"] = 0;
    summary["topups"] = 0;
    for (const auto& sid : targets) {
        auto stmt = co_await db->execSqlCoro(
            "SELECT gateway_id, period_start::text AS period_start,"
            " period_end::text AS period_end FROM rail_statement WHERE id = $1::uuid",
            sid);
        if (stmt.empty()) continue;
        auto tx = co_await db->newTransactionCoro();
        MatchCounts counts = co_await matchOne(
            tx, sid, fieldStr(stmt[0]["gateway_id"]),
            fieldStr(stmt[0]["period_start"]), fieldStr(stmt[0]["period_end"]));
        audit::AuditRecord rec = audit::forIdentity(
            ctx, "reconciliation.statement.match", "rail_statement", sid);
        rec.ipAddress = ipAddress;
        Json::Value after;
        after["matched"] = counts.matched;
        after["mismatched"] = counts.mismatched;
        after["unmatched"] = counts.unmatched;
        after["missing"] = counts.missing;
        after["topups"] = counts.topups;
        rec.afterState = after;
        co_await audit::record(tx, rec);
        db::CommitTransaction committer{std::move(tx)};
        const bool ok = co_await committer;
        if (!ok) {
            throw ApiError::unavailable("recon_unavailable",
                                        "Match run could not be committed");
        }
        summary["statementsProcessed"] = summary["statementsProcessed"].asInt() + 1;
        summary["matched"] = summary["matched"].asInt() + counts.matched;
        summary["mismatched"] = summary["mismatched"].asInt() + counts.mismatched;
        summary["unmatched"] = summary["unmatched"].asInt() + counts.unmatched;
        summary["missing"] = summary["missing"].asInt() + counts.missing;
        summary["topups"] = summary["topups"].asInt() + counts.topups;
    }
    co_return summary;
}

drogon::Task<Json::Value> listStatements(const std::string& gatewayId,
                                         int limit,
                                         const std::string& cursorTs,
                                         const std::string& cursorId) {
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    auto db = requireDb();
    const std::string cursorTsBind =
        cursorTs.empty() ? std::string("infinity") : cursorTs;
    const std::string cursorIdBind =
        cursorId.empty() ? std::string("ffffffff-ffff-ffff-ffff-ffffffffffff")
                         : cursorId;
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, gateway_id, period_start::text AS period_start,"
        " period_end::text AS period_end, source, status, line_count,"
        " matched_count, created_at::text AS created_at"
        " FROM rail_statement"
        " WHERE ($1 = '' OR gateway_id = $1)"
        " AND ($2 = 'infinity' OR (created_at, id) < ($2::timestamptz, $3::uuid))"
        " ORDER BY created_at DESC, id DESC LIMIT $4",
        gatewayId, cursorTsBind, cursorIdBind,
        static_cast<int64_t>(limit + 1));
    Json::Value items(Json::arrayValue);
    const bool hasMore = static_cast<int>(rows.size()) > limit;
    const int take = hasMore ? limit : static_cast<int>(rows.size());
    for (int i = 0; i < take; ++i) items.append(statementToJson(rows[i]));
    Json::Value out;
    out["items"] = items;
    if (hasMore && take > 0) {
        Json::Value cursor;
        cursor["createdAt"] = fieldStr(rows[take - 1]["created_at"]);
        cursor["id"] = fieldStr(rows[take - 1]["id"]);
        out["nextCursor"] = cursor;
    } else {
        out["nextCursor"] = Json::nullValue;
    }
    co_return out;
}

drogon::Task<Json::Value> listBreaks(const auth::IdentityCtx& ctx,
                                     const std::string& gatewayId,
                                     const std::string& status,
                                     const std::string& merchantIdOverride,
                                     int limit,
                                     const std::string& cursorTs,
                                     const std::string& cursorId) {
    std::string merchantScope = merchantIdOverride;
    if (ctx.isMerchant()) {
        if (!merchantScope.empty() && merchantScope != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden", "Merchants can only view their own breaks");
        }
        merchantScope = ctx.merchantId;
    }
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    auto db = requireDb();
    const std::string cursorTsBind =
        cursorTs.empty() ? std::string("infinity") : cursorTs;
    const std::string cursorIdBind =
        cursorId.empty() ? std::string("ffffffff-ffff-ffff-ffff-ffffffffffff")
                         : cursorId;
    auto rows = co_await db->execSqlCoro(
        "SELECT id::text AS id, gateway_id, break_type,"
        " statement_id::text AS statement_id,"
        " statement_line_id::text AS statement_line_id,"
        " transaction_id::text AS transaction_id,"
        " merchant_id::text AS merchant_id, expected_minor, actual_minor,"
        " currency, status, resolution_note, resolved_by,"
        " resolved_at::text AS resolved_at, created_at::text AS created_at"
        " FROM reconciliation_break"
        " WHERE ($1 = '' OR gateway_id = $1)"
        " AND ($2 = '' OR status = $2)"
        " AND ($3 = '' OR merchant_id = $3::uuid)"
        " AND ($4 = 'infinity' OR (created_at, id) < ($4::timestamptz, $5::uuid))"
        " ORDER BY created_at DESC, id DESC LIMIT $6",
        gatewayId, status, merchantScope, cursorTsBind, cursorIdBind,
        static_cast<int64_t>(limit + 1));
    Json::Value items(Json::arrayValue);
    const bool hasMore = static_cast<int>(rows.size()) > limit;
    const int take = hasMore ? limit : static_cast<int>(rows.size());
    for (int i = 0; i < take; ++i) {
        const auto& row = rows[i];
        Json::Value j;
        j["id"] = fieldStr(row["id"]);
        j["gatewayId"] = fieldStr(row["gateway_id"]);
        j["breakType"] = fieldStr(row["break_type"]);
        j["statementId"] = row["statement_id"].isNull()
                               ? Json::nullValue
                               : Json::Value(fieldStr(row["statement_id"]));
        j["statementLineId"] = row["statement_line_id"].isNull()
                                   ? Json::nullValue
                                   : Json::Value(fieldStr(row["statement_line_id"]));
        j["transactionId"] = row["transaction_id"].isNull()
                                 ? Json::nullValue
                                 : Json::Value(fieldStr(row["transaction_id"]));
        j["merchantId"] = row["merchant_id"].isNull()
                              ? Json::nullValue
                              : Json::Value(fieldStr(row["merchant_id"]));
        j["expectedMinor"] = row["expected_minor"].isNull()
                                 ? Json::nullValue
                                 : Json::Value(row["expected_minor"].as<int64_t>());
        j["actualMinor"] = row["actual_minor"].isNull()
                               ? Json::nullValue
                               : Json::Value(row["actual_minor"].as<int64_t>());
        j["currency"] = fieldStr(row["currency"]);
        j["status"] = fieldStr(row["status"]);
        j["resolutionNote"] = fieldStr(row["resolution_note"]);
        j["resolvedBy"] = fieldStr(row["resolved_by"]);
        j["resolvedAt"] = row["resolved_at"].isNull()
                              ? Json::nullValue
                              : Json::Value(fieldStr(row["resolved_at"]));
        j["createdAt"] = fieldStr(row["created_at"]);
        items.append(j);
    }
    Json::Value out;
    out["items"] = items;
    if (hasMore && take > 0) {
        Json::Value cursor;
        cursor["createdAt"] = fieldStr(rows[take - 1]["created_at"]);
        cursor["id"] = fieldStr(rows[take - 1]["id"]);
        out["nextCursor"] = cursor;
    } else {
        out["nextCursor"] = Json::nullValue;
    }
    co_return out;
}

drogon::Task<Json::Value> resolveBreak(const auth::IdentityCtx& ctx,
                                       const std::string& breakId,
                                       const std::string& status,
                                       const std::string& resolutionNote,
                                       const std::string& ipAddress) {
    requireOperator(ctx);
    if (status != "resolved" && status != "ignored" && status != "open") {
        throw ApiError::badRequest("invalid_status",
                                   "status must be resolved, ignored or open");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto rows = co_await tx->execSqlCoro(
        "SELECT id::text AS id, gateway_id, break_type, status,"
        " resolution_note, merchant_id::text AS merchant_id,"
        " expected_minor, actual_minor, currency"
        " FROM reconciliation_break WHERE id = $1::uuid FOR UPDATE",
        breakId);
    if (rows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("break_not_found", "Break not found");
    }
    Json::Value before;
    before["status"] = fieldStr(rows[0]["status"]);
    before["resolutionNote"] = fieldStr(rows[0]["resolution_note"]);

    const std::string resolvedBy =
        status == "open" ? std::string{} : ctx.subjectId;
    auto updated = co_await tx->execSqlCoro(
        "UPDATE reconciliation_break SET status = $1, resolution_note = $2,"
        " resolved_by = $3,"
        " resolved_at = CASE WHEN $1 = 'open' THEN NULL ELSE now() END,"
        " updated_at = now() WHERE id = $4::uuid RETURNING id::text",
        status, resolutionNote, resolvedBy, breakId);
    (void)updated;

    Json::Value after;
    after["status"] = status;
    after["resolutionNote"] = resolutionNote;
    after["gatewayId"] = fieldStr(rows[0]["gateway_id"]);
    after["breakType"] = fieldStr(rows[0]["break_type"]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "reconciliation.break.resolve", "reconciliation_break", breakId);
    rec.merchantId = fieldStr(rows[0]["merchant_id"]);
    rec.beforeState = before;
    rec.afterState = after;
    rec.ipAddress = ipAddress;
    co_await audit::record(tx, rec);

    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("recon_unavailable",
                                    "Break update could not be committed");
    }
    auto fresh = co_await db->execSqlCoro(
        "SELECT id::text AS id, gateway_id, break_type,"
        " statement_id::text AS statement_id,"
        " statement_line_id::text AS statement_line_id,"
        " transaction_id::text AS transaction_id,"
        " merchant_id::text AS merchant_id, expected_minor, actual_minor,"
        " currency, status, resolution_note, resolved_by,"
        " resolved_at::text AS resolved_at, created_at::text AS created_at"
        " FROM reconciliation_break WHERE id = $1::uuid",
        breakId);
    const auto& row = fresh[0];
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["gatewayId"] = fieldStr(row["gateway_id"]);
    j["breakType"] = fieldStr(row["break_type"]);
    j["status"] = fieldStr(row["status"]);
    j["resolutionNote"] = fieldStr(row["resolution_note"]);
    j["resolvedBy"] = fieldStr(row["resolved_by"]);
    j["resolvedAt"] = row["resolved_at"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["resolved_at"]));
    j["createdAt"] = fieldStr(row["created_at"]);
    co_return j;
}

drogon::Task<ReconReport> buildReport(const std::string& gatewayId,
                                      const std::string& from,
                                      const std::string& to) {
    ReconReport report;
    report.gatewayId = gatewayId;
    report.from = from;
    report.to = to;
    auto db = requireDb();

    auto internal = co_await db->execSqlCoro(
        "SELECT count(*)::bigint AS n,"
        " COALESCE(SUM(amount_minor),0)::bigint AS gross,"
        " COALESCE(SUM(fee_minor),0)::bigint AS fees"
        " FROM \"transaction\""
        " WHERE rail_id = $1 AND type = 'inflow' AND status = 'succeeded'"
        " AND created_at >= $2::timestamptz AND created_at < $3::date + interval '1 day'",
        gatewayId, from, to);
    if (!internal.empty()) {
        report.internalCount = internal[0]["n"].as<int64_t>();
        report.internalGrossMinor = internal[0]["gross"].as<int64_t>();
        report.internalFeeMinor = internal[0]["fees"].as<int64_t>();
    }

    auto rail = co_await db->execSqlCoro(
        "SELECT count(*)::bigint AS n,"
        " COALESCE(SUM(amount_minor),0)::bigint AS gross,"
        " count(*) FILTER (WHERE match_status = 'matched')::bigint AS matched,"
        " COALESCE(SUM(amount_minor) FILTER (WHERE match_status = 'matched'),0)::bigint AS matched_gross,"
        " count(*) FILTER (WHERE match_status = 'mismatched' AND matched_transaction_id IS NOT NULL AND kind IN ('collection','payout'))::bigint AS mismatched"
        " FROM rail_statement_line"
        " WHERE gateway_id = $1 AND created_at >= $2::timestamptz"
        " AND created_at < $3::date + interval '1 day' AND kind IN ('collection','payout')",
        gatewayId, from, to);
    if (!rail.empty()) {
        report.railLineCount = rail[0]["n"].as<int64_t>();
        report.railGrossMinor = rail[0]["gross"].as<int64_t>();
        report.matchedCount = rail[0]["matched"].as<int64_t>();
        report.matchedGrossMinor = rail[0]["matched_gross"].as<int64_t>();
        report.mismatchedCount = rail[0]["mismatched"].as<int64_t>();
    }
    report.unmatchedCount = report.railLineCount - report.matchedCount -
                            report.mismatchedCount;
    if (report.unmatchedCount < 0) report.unmatchedCount = 0;

    auto breaks = co_await db->execSqlCoro(
        "SELECT count(*) FILTER (WHERE break_type = 'missing_in_statement')::bigint AS missing,"
        " count(*) FILTER (WHERE status = 'open')::bigint AS open_n,"
        " count(*) FILTER (WHERE status = 'resolved')::bigint AS resolved_n"
        " FROM reconciliation_break"
        " WHERE gateway_id = $1 AND created_at >= $2::timestamptz"
        " AND created_at < $3::date + interval '1 day'",
        gatewayId, from, to);
    if (!breaks.empty()) {
        report.missingCount = breaks[0]["missing"].as<int64_t>();
        report.openBreaks = breaks[0]["open_n"].as<int64_t>();
        report.resolvedBreaks = breaks[0]["resolved_n"].as<int64_t>();
    }
    co_return report;
}

std::string reconciliationReportToCsv(const ReconReport& r) {
    std::ostringstream os;
    os << "# MagmaPay reconciliation report\n";
    os << "# gateway_id," << r.gatewayId << "\n";
    os << "# period_from," << r.from << "\n";
    os << "# period_to," << r.to << "\n";
    os << "metric,value\n";
    os << "internal_count," << r.internalCount << "\n";
    os << "internal_gross_minor," << r.internalGrossMinor << "\n";
    os << "internal_fee_minor," << r.internalFeeMinor << "\n";
    os << "rail_line_count," << r.railLineCount << "\n";
    os << "rail_gross_minor," << r.railGrossMinor << "\n";
    os << "matched_count," << r.matchedCount << "\n";
    os << "matched_gross_minor," << r.matchedGrossMinor << "\n";
    os << "mismatched_count," << r.mismatchedCount << "\n";
    os << "unmatched_count," << r.unmatchedCount << "\n";
    os << "missing_in_statement_count," << r.missingCount << "\n";
    os << "open_breaks," << r.openBreaks << "\n";
    os << "resolved_breaks," << r.resolvedBreaks << "\n";
    return os.str();
}

}  // namespace magmapay::recon
