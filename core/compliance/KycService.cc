#include "KycService.h"
#include "KycPolicy.h"
#include "ScreeningService.h"
#include "../audit/AuditService.h"
#include "../db/TransactionUtil.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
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

bool isCompliancePlatform(const auth::IdentityCtx& ctx) {
    return ctx.isPlatform() &&
           (ctx.role == "super_admin" || ctx.role == "operator" ||
            ctx.role == "compliance");
}

// Resolves the merchant the caller may act on: merchants are pinned to
// their own id; platform callers must name one (or get their ctx merchant).
std::string merchantScopeOf(const auth::IdentityCtx& ctx,
                            const std::string& requested) {
    if (ctx.isMerchant()) return ctx.merchantId;
    return requested.empty() ? ctx.merchantId : requested;
}

void requireMerchantAccess(const auth::IdentityCtx& ctx,
                           const std::string& merchantId) {
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required");
    }
    if (ctx.isMerchant() && ctx.merchantId != merchantId) {
        throw ApiError::forbidden("forbidden",
                                  "Merchants can only access their own KYC");
    }
    if (!ctx.isMerchant() && !isCompliancePlatform(ctx) &&
        ctx.role != "finance_admin") {
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
}

void requireKycWriter(const auth::IdentityCtx& ctx) {
    if (ctx.isMerchant()) {
        if (ctx.role == "admin" || ctx.role == "finance") return;
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
    if (!isCompliancePlatform(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Insufficient role for this operation");
    }
}

Json::Value documentToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["docType"] = fieldStr(row["doc_type"]);
    j["documentRef"] = fieldStr(row["document_ref"]);
    j["status"] = fieldStr(row["status"]);
    j["reviewNote"] = fieldStr(row["review_note"]);
    j["createdAt"] = fieldStr(row["created_at"]);
    j["reviewedAt"] = row["reviewed_at"].isNull()
                          ? Json::nullValue
                          : Json::Value(fieldStr(row["reviewed_at"]));
    return j;
}

const char* kDocumentCols =
    "id::text AS id, merchant_id::text AS merchant_id, doc_type,"
    " document_ref, status, review_note, created_at::text AS created_at,"
    " reviewed_at::text AS reviewed_at";

}  // namespace

drogon::Task<void> requireKycGate(const drogon::orm::DbClientPtr& db,
                                  const std::string& merchantId) {
    auto rows = co_await db->execSqlCoro(
        "SELECT kyc_status FROM merchant WHERE id = $1::uuid", merchantId);
    if (rows.empty()) {
        throw ApiError::notFound("merchant_not_found", "Merchant not found");
    }
    const std::string status = fieldStr(rows[0]["kyc_status"]);
    if (kycBlocksTransactions(status)) {
        throw ApiError::forbidden(
            "kyc_not_approved",
            "Merchant KYC is " + status + "; transactions are blocked");
    }
}

drogon::Task<Json::Value> addKycDocument(const auth::IdentityCtx& ctx,
                                         const std::string& merchantIdIn,
                                         const std::string& docType,
                                         const std::string& documentRef,
                                         const std::string& ipAddress) {
    const std::string merchantId = merchantScopeOf(ctx, merchantIdIn);
    requireMerchantAccess(ctx, merchantId);
    requireKycWriter(ctx);
    if (!validKycDocumentType(docType)) {
        throw ApiError::badRequest("invalid_document_type",
                                   "Unknown KYC document type");
    }
    if (documentRef.empty()) {
        throw ApiError::badRequest("document_ref_required",
                                   "documentRef is required");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string insertSql =
        std::string("INSERT INTO merchant_kyc_document (merchant_id,"
                    " doc_type, document_ref, submitted_by) VALUES"
                    " ($1::uuid, $2, $3, $4::uuid) RETURNING ") +
        kDocumentCols;
    auto rows = co_await tx->execSqlCoro(
        insertSql, merchantId, docType, documentRef, ctx.subjectId);
    Json::Value out = documentToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "merchant.kyc.document.add", "merchant_kyc_document",
        fieldStr(rows[0]["id"]));
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("kyc_unavailable",
                                    "KYC service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> listKycDocuments(const auth::IdentityCtx& ctx,
                                           const std::string& merchantIdIn) {
    const std::string merchantId = merchantScopeOf(ctx, merchantIdIn);
    requireMerchantAccess(ctx, merchantId);
    auto db = requireDb();
    const std::string sql =
        std::string("SELECT ") + kDocumentCols +
        " FROM merchant_kyc_document WHERE merchant_id = $1::uuid"
        " ORDER BY created_at DESC LIMIT 200";
    auto rows = co_await db->execSqlCoro(sql, merchantId);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(documentToJson(row));
    co_return out;
}

drogon::Task<Json::Value> reviewKycDocument(const auth::IdentityCtx& ctx,
                                            const std::string& documentId,
                                            const std::string& decision,
                                            const std::string& note,
                                            const std::string& ipAddress) {
    if (!isCompliancePlatform(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform compliance role required");
    }
    if (decision != "approved" && decision != "rejected") {
        throw ApiError::badRequest("invalid_decision",
                                   "decision must be approved or rejected");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    const std::string selectSql =
        std::string("SELECT ") + kDocumentCols +
        " FROM merchant_kyc_document WHERE id = $1::uuid FOR UPDATE";
    auto before = co_await tx->execSqlCoro(selectSql, documentId);
    if (before.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("document_not_found",
                                 "KYC document not found");
    }
    const Json::Value beforeJson = documentToJson(before[0]);
    const std::string merchantId = fieldStr(before[0]["merchant_id"]);
    const std::string updateSql =
        std::string("UPDATE merchant_kyc_document SET status = $1,"
                    " reviewed_by = $2::uuid, reviewed_at = now(),"
                    " review_note = $3, updated_at = now()"
                    " WHERE id = $4::uuid RETURNING ") +
        kDocumentCols;
    auto rows = co_await tx->execSqlCoro(updateSql, decision, ctx.subjectId,
                                         note, documentId);
    Json::Value out = documentToJson(rows[0]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "merchant.kyc.document.review", "merchant_kyc_document",
        documentId);
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    rec.beforeState = beforeJson;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("kyc_unavailable",
                                    "KYC service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> submitKyc(const auth::IdentityCtx& ctx,
                                    const std::string& merchantIdIn,
                                    const std::string& ipAddress) {
    const std::string merchantId = merchantScopeOf(ctx, merchantIdIn);
    requireMerchantAccess(ctx, merchantId);
    requireKycWriter(ctx);
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto mrows = co_await tx->execSqlCoro(
        "SELECT tier, kyc_status FROM merchant WHERE id = $1::uuid"
        " FOR UPDATE",
        merchantId);
    if (mrows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("merchant_not_found", "Merchant not found");
    }
    const std::string tier = fieldStr(mrows[0]["tier"]);
    const std::string kycStatus = fieldStr(mrows[0]["kyc_status"]);
    if (kycStatus == "approved") {
        if (tx) tx->rollback();
        throw ApiError::conflict("kyc_already_approved",
                                 "Merchant KYC is already approved");
    }
    if (kycStatus != "draft" && kycStatus != "rejected" &&
        kycStatus != "suspended") {
        if (tx) tx->rollback();
        throw ApiError::conflict("kyc_not_submittable",
                                 "KYC can only be submitted from draft, "
                                 "rejected or suspended");
    }
    // Every tier-required document type must be present (any status).
    auto docs = co_await tx->execSqlCoro(
        "SELECT DISTINCT doc_type FROM merchant_kyc_document"
        " WHERE merchant_id = $1::uuid",
        merchantId);
    std::set<std::string> present;
    for (const auto& d : docs) present.insert(fieldStr(d["doc_type"]));
    std::string missing;
    for (const auto& req : requiredDocumentsForTier(tier)) {
        if (!present.count(req)) {
            if (!missing.empty()) missing += ", ";
            missing += req;
        }
    }
    if (!missing.empty()) {
        if (tx) tx->rollback();
        throw ApiError::badRequest(
            "kyc_documents_missing",
            "Missing required KYC documents: " + missing);
    }
    auto updated = co_await tx->execSqlCoro(
        "UPDATE merchant SET kyc_status = 'submitted', updated_at = now()"
        " WHERE id = $1::uuid RETURNING tier, kyc_status, risk_level",
        merchantId);
    Json::Value out;
    out["merchantId"] = merchantId;
    out["tier"] = fieldStr(updated[0]["tier"]);
    out["kycStatus"] = fieldStr(updated[0]["kyc_status"]);
    out["riskLevel"] = fieldStr(updated[0]["risk_level"]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "merchant.kyc.submit", "merchant", merchantId);
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    Json::Value before;
    before["kycStatus"] = kycStatus;
    rec.beforeState = before;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("kyc_unavailable",
                                    "KYC service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> reviewKyc(const auth::IdentityCtx& ctx,
                                    const std::string& merchantIdIn,
                                    const std::string& decision,
                                    const std::string& riskLevel,
                                    const std::string& ipAddress) {
    if (!isCompliancePlatform(ctx)) {
        throw ApiError::forbidden("forbidden",
                                  "Platform compliance role required");
    }
    if (decision != "under_review" && decision != "approved" &&
        decision != "rejected") {
        throw ApiError::badRequest(
            "invalid_decision",
            "decision must be under_review, approved or rejected");
    }
    if (!riskLevel.empty() && riskLevel != "low" && riskLevel != "medium" &&
        riskLevel != "high") {
        throw ApiError::badRequest("invalid_risk_level",
                                   "riskLevel must be low, medium or high");
    }
    const std::string merchantId = merchantScopeOf(ctx, merchantIdIn);
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required");
    }
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto mrows = co_await tx->execSqlCoro(
        "SELECT tier, kyc_status, risk_level FROM merchant"
        " WHERE id = $1::uuid FOR UPDATE",
        merchantId);
    if (mrows.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("merchant_not_found", "Merchant not found");
    }
    const std::string tier = fieldStr(mrows[0]["tier"]);
    const std::string kycStatus = fieldStr(mrows[0]["kyc_status"]);
    const std::string oldRisk = fieldStr(mrows[0]["risk_level"]);
    if (kycStatus != "submitted" && kycStatus != "under_review") {
        if (tx) tx->rollback();
        throw ApiError::conflict("kyc_not_in_review",
                                 "KYC is not awaiting review");
    }
    if (decision == "approved") {
        // All required documents must be approved.
        auto docs = co_await tx->execSqlCoro(
            "SELECT doc_type, status FROM merchant_kyc_document"
            " WHERE merchant_id = $1::uuid ORDER BY created_at DESC",
            merchantId);
        std::set<std::string> approvedTypes;
        for (const auto& d : docs) {
            if (fieldStr(d["status"]) == "approved") {
                approvedTypes.insert(fieldStr(d["doc_type"]));
            }
        }
        std::string missing;
        for (const auto& req : requiredDocumentsForTier(tier)) {
            if (!approvedTypes.count(req)) {
                if (!missing.empty()) missing += ", ";
                missing += req;
            }
        }
        if (!missing.empty()) {
            if (tx) tx->rollback();
            throw ApiError::conflict(
                "kyc_documents_incomplete",
                "KYC documents not all approved: " + missing);
        }
        const std::string latestScreening =
            co_await latestMerchantScreeningDecision(tx, merchantId);
        if (latestScreening == "blocked") {
            if (tx) tx->rollback();
            throw ApiError::conflict(
                "screening_blocked",
                "Merchant is blocked by sanctions screening; resolve the "
                "compliance alert and re-screen before approving KYC");
        }
    }
    const std::string newRisk = riskLevel.empty() ? oldRisk : riskLevel;
    auto updated = co_await tx->execSqlCoro(
        "UPDATE merchant SET kyc_status = $1, risk_level = $2,"
        " updated_at = now() WHERE id = $3::uuid"
        " RETURNING tier, kyc_status, risk_level",
        decision, newRisk, merchantId);
    Json::Value out;
    out["merchantId"] = merchantId;
    out["tier"] = fieldStr(updated[0]["tier"]);
    out["kycStatus"] = fieldStr(updated[0]["kyc_status"]);
    out["riskLevel"] = fieldStr(updated[0]["risk_level"]);
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "merchant.kyc.review", "merchant", merchantId);
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    Json::Value before;
    before["kycStatus"] = kycStatus;
    before["riskLevel"] = oldRisk;
    rec.beforeState = before;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("kyc_unavailable",
                                    "KYC service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> recordMerchantConsent(const auth::IdentityCtx& ctx,
                                                const std::string& merchantIdIn,
                                                const std::string& version,
                                                const std::string& ipAddress) {
    const std::string merchantId = merchantScopeOf(ctx, merchantIdIn);
    requireMerchantAccess(ctx, merchantId);
    requireKycWriter(ctx);
    const std::string consentVersion =
        version.empty() ? "1.0" : version;
    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    auto updated = co_await tx->execSqlCoro(
        "UPDATE merchant SET settings = settings || jsonb_build_object("
        " 'dataConsent', jsonb_build_object('version', $1::text,"
        " 'givenAt', to_char(now() AT TIME ZONE 'UTC',"
        " 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'), 'givenBy', $2::text)),"
        " updated_at = now() WHERE id = $3::uuid"
        " RETURNING settings",
        consentVersion, ctx.subjectId, merchantId);
    if (updated.empty()) {
        if (tx) tx->rollback();
        throw ApiError::notFound("merchant_not_found", "Merchant not found");
    }
    Json::Value out;
    out["merchantId"] = merchantId;
    out["consent"] = updated[0]["settings"].isNull()
                          ? Json::Value(Json::objectValue)
                          : updated[0]["settings"].as<Json::Value>()["dataConsent"];
    audit::AuditRecord rec = audit::forIdentity(
        ctx, "merchant.consent.record", "merchant", merchantId);
    rec.merchantId = merchantId;
    rec.ipAddress = ipAddress;
    rec.afterState = out;
    co_await audit::record(tx, rec);
    db::CommitTransaction committer{std::move(tx)};
    const bool ok = co_await committer;
    if (!ok) {
        throw ApiError::unavailable("kyc_unavailable",
                                    "KYC service unavailable");
    }
    co_return out;
}

drogon::Task<Json::Value> getKycSummary(const auth::IdentityCtx& ctx,
                                        const std::string& merchantIdIn) {
    const std::string merchantId = merchantScopeOf(ctx, merchantIdIn);
    requireMerchantAccess(ctx, merchantId);
    auto db = requireDb();
    auto mrows = co_await db->execSqlCoro(
        "SELECT tier, kyc_status, risk_level, settings FROM merchant"
        " WHERE id = $1::uuid",
        merchantId);
    if (mrows.empty()) {
        throw ApiError::notFound("merchant_not_found", "Merchant not found");
    }
    const std::string tier = fieldStr(mrows[0]["tier"]);
    const std::string sql =
        std::string("SELECT ") + kDocumentCols +
        " FROM merchant_kyc_document WHERE merchant_id = $1::uuid"
        " ORDER BY created_at DESC LIMIT 200";
    auto docs = co_await db->execSqlCoro(sql, merchantId);
    Json::Value documents(Json::arrayValue);
    std::set<std::string> approvedTypes;
    std::set<std::string> presentTypes;
    for (const auto& d : docs) {
        documents.append(documentToJson(d));
        presentTypes.insert(fieldStr(d["doc_type"]));
        if (fieldStr(d["status"]) == "approved") {
            approvedTypes.insert(fieldStr(d["doc_type"]));
        }
    }
    Json::Value required(Json::arrayValue);
    for (const auto& req : requiredDocumentsForTier(tier)) {
        Json::Value item;
        item["docType"] = req;
        item["present"] = presentTypes.count(req) > 0;
        item["approved"] = approvedTypes.count(req) > 0;
        required.append(item);
    }
    Json::Value out;
    out["merchantId"] = merchantId;
    out["tier"] = tier;
    out["kycStatus"] = fieldStr(mrows[0]["kyc_status"]);
    out["riskLevel"] = fieldStr(mrows[0]["risk_level"]);
    out["requiredDocuments"] = required;
    out["documents"] = documents;
    const Json::Value settings =
        mrows[0]["settings"].isNull()
            ? Json::Value(Json::objectValue)
            : mrows[0]["settings"].as<Json::Value>();
    out["consent"] = settings.isObject() && settings.isMember("dataConsent")
                         ? settings["dataConsent"]
                         : Json::nullValue;
    co_return out;
}

}  // namespace magmapay::compliance
