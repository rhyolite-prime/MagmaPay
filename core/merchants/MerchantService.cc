#include "MerchantService.h"
#include "../auth/Crypto.h"
#include "../auth/PasswordHasher.h"
#include "../db/TransactionUtil.h"
#include "../compliance/ScreeningService.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <cctype>

namespace magmapay::merchants {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

std::string normalizeLower(std::string s, bool stripSpaces) {
    std::string out;
    for (unsigned char c : s) {
        if (stripSpaces && std::isspace(c)) continue;
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool isUniqueViolation(const drogon::orm::DrogonDbException& e) {
    const std::string msg = e.base().what();
    return msg.find("duplicate key") != std::string::npos ||
           msg.find("unique") != std::string::npos;
}

Json::Value rowToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantCode"] = fieldStr(row["merchant_code"]);
    j["legalName"] = fieldStr(row["legal_name"]);
    j["tier"] = fieldStr(row["tier"]);
    j["kycStatus"] = fieldStr(row["kyc_status"]);
    j["riskLevel"] = fieldStr(row["risk_level"]);
    j["status"] = fieldStr(row["status"]);
    j["defaultCurrency"] = fieldStr(row["default_currency"]);
    j["requireTotp"] = row["require_totp"].as<bool>();
    j["createdAt"] = fieldStr(row["created_at"]);
    j["updatedAt"] = fieldStr(row["updated_at"]);
    return j;
}

constexpr const char* kMerchantCols =
    "id::text AS id, merchant_code, legal_name, tier, kyc_status, risk_level,"
    " status, default_currency, require_totp, created_at::text AS created_at,"
    " updated_at::text AS updated_at";

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("merchant_unavailable",
                                    "Merchant service unavailable");
    }
    return db;
}

}  // namespace

drogon::Task<CreateMerchantResult> createMerchant(CreateMerchantRequest req) {
    req.merchantCode = normalizeLower(std::move(req.merchantCode), true);
    req.adminEmail = normalizeLower(std::move(req.adminEmail), true);
    if (req.merchantCode.size() < 3 || req.merchantCode.size() > 64 ||
        req.merchantCode.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") !=
            std::string::npos) {
        throw ApiError::badRequest(
            "invalid_merchant_code",
            "merchantCode must be 3-64 chars of [a-z0-9_-]");
    }
    if (req.legalName.empty()) {
        throw ApiError::badRequest("invalid_request", "legalName is required");
    }
    if (req.tier.empty()) req.tier = "registered_company";
    if (req.tier != "individual" && req.tier != "sole_proprietor" &&
        req.tier != "registered_company") {
        throw ApiError::badRequest("invalid_tier", "Unknown merchant tier");
    }
    if (req.riskLevel.empty()) req.riskLevel = "medium";
    if (req.riskLevel != "low" && req.riskLevel != "medium" &&
        req.riskLevel != "high") {
        throw ApiError::badRequest("invalid_risk_level", "Unknown risk level");
    }
    if (req.adminEmail.find('@') == std::string::npos) {
        throw ApiError::badRequest("invalid_email", "adminEmail must be an email");
    }
    CreateMerchantResult result;
    std::string adminPassword = req.adminPassword;
    if (adminPassword.empty()) {
        adminPassword = crypto::randomHex(9);  // 18 chars, returned once
        result.temporaryPassword = adminPassword;
    } else if (adminPassword.size() < 8) {
        throw ApiError::badRequest("weak_password",
                                   "adminPassword must be at least 8 characters");
    }
    const std::string passwordHash = auth::hashPassword(adminPassword);

    auto db = requireDb();
    auto tx = co_await db->newTransactionCoro();
    try {
        auto rows = co_await tx->execSqlCoro(
            "INSERT INTO merchant (merchant_code, legal_name, tier, kyc_status,"
            " risk_level, status, require_totp) VALUES ($1,$2,$3,'draft',$4,'pending',$5)"
            " RETURNING " +
                std::string(kMerchantCols),
            req.merchantCode, req.legalName, req.tier, req.riskLevel, req.requireTotp);
        const std::string merchantId = fieldStr(rows[0]["id"]);
        result.merchant = rowToJson(rows[0]);
        co_await tx->execSqlCoro(
            "INSERT INTO wallet (merchant_id, currency) VALUES ($1::uuid, 'GHS')",
            merchantId);
        co_await tx->execSqlCoro(
            "INSERT INTO merchant_user (merchant_id, email, role, status, password_hash)"
            " VALUES ($1::uuid, $2, 'admin', 'active', $3)",
            merchantId, req.adminEmail, passwordHash);
        db::CommitTransaction committer{std::move(tx)};
        if (!(co_await committer)) {
            throw ApiError::unavailable("merchant_unavailable",
                                        "Merchant creation could not commit");
        }
        // FR-16.2: screen the legal name at onboarding. Runs on the plain
        // client after commit so its evidence (result + alert) persists
        // independently; a screening failure never blocks onboarding
        // (fail-open with a loud log — the KYC gate still applies).
        try {
            const auto outcome = co_await compliance::screenName(
                db, merchantId, "merchant", req.legalName, req.legalName,
                merchantId);
            if (outcome.decision == "blocked") {
                LOG_WARN << "merchant " << merchantId
                         << " screened BLOCKED at onboarding ("
                         << outcome.source << ": " << outcome.matchedName
                         << ")";
            }
        } catch (const std::exception& e) {
            LOG_ERROR << "onboarding screening failed for merchant "
                      << merchantId << ": " << e.what();
        }
        co_return result;
    } catch (const ApiError&) {
        throw;
    } catch (const drogon::orm::DrogonDbException& e) {
        if (tx) tx->rollback();
        if (isUniqueViolation(e)) {
            throw ApiError::conflict(
                "merchant_exists",
                "A merchant with this code or admin email already exists");
        }
        LOG_ERROR << "createMerchant failed: " << e.base().what();
        throw ApiError::unavailable("merchant_unavailable",
                                    "Merchant service unavailable");
    }
}

drogon::Task<Json::Value> getMerchant(const std::string& merchantId) {
    auto db = requireDb();
    try {
        auto rows = co_await db->execSqlCoro(
            std::string("SELECT ") + kMerchantCols +
                " FROM merchant WHERE id = $1::uuid",
            merchantId);
        if (rows.empty()) {
            throw ApiError::notFound("merchant_not_found", "Merchant not found");
        }
        co_return rowToJson(rows[0]);
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "getMerchant failed: " << e.what();
        throw ApiError::unavailable("merchant_unavailable",
                                    "Merchant service unavailable");
    }
}

drogon::Task<Json::Value> listMerchants(int limit, const std::string& cursorTs,
                                        const std::string& cursorId) {
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    auto db = requireDb();
    try {
        // Empty cursor: PG infers $n::uuid/$n::timestamptz param types
        // at bind time and rejects '' before the $n = '' guard can
        // short-circuit. Infinity/max-uuid sentinels make the tuple
        // predicate always-true, i.e. first page.
        const std::string cursorTsBind =
            cursorTs.empty() ? std::string("infinity") : cursorTs;
        const std::string cursorIdBind =
            cursorId.empty() ? std::string("ffffffff-ffff-ffff-ffff-ffffffffffff") : cursorId;
        auto rows = co_await db->execSqlCoro(
            std::string("SELECT ") + kMerchantCols +
                " FROM merchant"
                " WHERE ($1 = '' OR (created_at, id) < ($1::timestamptz, $2::uuid))"
                " ORDER BY created_at DESC, id DESC LIMIT $3",
            cursorTsBind, cursorIdBind, static_cast<int64_t>(limit + 1));
        Json::Value items(Json::arrayValue);
        const bool hasMore = static_cast<int>(rows.size()) > limit;
        const int take = hasMore ? limit : static_cast<int>(rows.size());
        for (int i = 0; i < take; ++i) items.append(rowToJson(rows[i]));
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
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "listMerchants failed: " << e.what();
        throw ApiError::unavailable("merchant_unavailable",
                                    "Merchant service unavailable");
    }
}

drogon::Task<Json::Value> setMerchantStatus(const std::string& merchantId,
                                            const std::string& status,
                                            const std::string& kycStatus) {
    if (!status.empty() && status != "pending" && status != "active" &&
        status != "suspended" && status != "terminated") {
        throw ApiError::badRequest("invalid_status", "Unknown merchant status");
    }
    if (!kycStatus.empty() && kycStatus != "draft" && kycStatus != "submitted" &&
        kycStatus != "under_review" && kycStatus != "approved" &&
        kycStatus != "rejected" && kycStatus != "suspended") {
        throw ApiError::badRequest("invalid_kyc_status", "Unknown KYC status");
    }
    if (status.empty() && kycStatus.empty()) {
        throw ApiError::badRequest("invalid_request",
                                   "status or kycStatus is required");
    }
    auto db = requireDb();
    try {
        // FR-16.2: a blocked sanctions screening prevents activation and
        // KYC approval until resolved/re-screened clear.
        if (status == "active" || kycStatus == "approved") {
            const std::string latest =
                co_await compliance::latestMerchantScreeningDecision(
                    db, merchantId);
            if (latest == "blocked") {
                throw ApiError::conflict(
                    "screening_blocked",
                    "Merchant is blocked by sanctions screening");
            }
        }
        auto rows = co_await db->execSqlCoro(
            "UPDATE merchant SET"
            " status = CASE WHEN $2 = '' THEN status ELSE $2 END,"
            " kyc_status = CASE WHEN $3 = '' THEN kyc_status ELSE $3 END"
            " WHERE id = $1::uuid RETURNING " +
                std::string(kMerchantCols),
            merchantId, status, kycStatus);
        if (rows.empty()) {
            throw ApiError::notFound("merchant_not_found", "Merchant not found");
        }
        co_return rowToJson(rows[0]);
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "setMerchantStatus failed: " << e.what();
        throw ApiError::unavailable("merchant_unavailable",
                                    "Merchant service unavailable");
    }
}

drogon::Task<Json::Value> getMerchantLimits(const std::string& merchantId) {
    auto db = requireDb();
    try {
        auto exists = co_await db->execSqlCoro(
            "SELECT 1 FROM merchant WHERE id = $1::uuid LIMIT 1", merchantId);
        if (exists.empty()) {
            throw ApiError::notFound("merchant_not_found", "Merchant not found");
        }
        auto rows = co_await db->execSqlCoro(
            "SELECT id::text AS id, rail_id, kind, daily_limit_minor,"
            " per_txn_max_minor FROM merchant_limit"
            " WHERE merchant_id = $1::uuid ORDER BY kind, rail_id NULLS FIRST",
            merchantId);
        Json::Value items(Json::arrayValue);
        for (const auto& row : rows) {
            Json::Value item;
            item["id"] = fieldStr(row["id"]);
            item["railId"] =
                row["rail_id"].isNull() ? Json::nullValue
                                        : Json::Value(fieldStr(row["rail_id"]));
            item["kind"] = fieldStr(row["kind"]);
            item["dailyLimitMinor"] =
                row["daily_limit_minor"].isNull()
                    ? Json::nullValue
                    : Json::Value(row["daily_limit_minor"].as<int64_t>());
            item["perTxnMaxMinor"] =
                row["per_txn_max_minor"].isNull()
                    ? Json::nullValue
                    : Json::Value(row["per_txn_max_minor"].as<int64_t>());
            items.append(item);
        }
        Json::Value out;
        out["items"] = items;
        co_return out;
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "getMerchantLimits failed: " << e.what();
        throw ApiError::unavailable("merchant_unavailable",
                                    "Merchant service unavailable");
    }
}

drogon::Task<Json::Value> upsertMerchantLimit(const std::string& merchantId,
                                              const std::string& railId,
                                              const std::string& kind,
                                              bool hasDaily,
                                              int64_t dailyLimitMinor,
                                              bool hasPerTxn,
                                              int64_t perTxnMaxMinor) {
    if (kind != "payout" && kind != "transfer") {
        throw ApiError::badRequest("invalid_limit", "kind must be payout or transfer");
    }
    if ((hasDaily && dailyLimitMinor < 0) || (hasPerTxn && perTxnMaxMinor < 0)) {
        throw ApiError::badRequest("invalid_limit", "Limits must be >= 0");
    }
    auto db = requireDb();
    try {
        auto rows = co_await db->execSqlCoro(
            "INSERT INTO merchant_limit (merchant_id, rail_id, kind,"
            " daily_limit_minor, per_txn_max_minor)"
            " VALUES ($1::uuid, $2, $3, $4, $5)"
            " ON CONFLICT (merchant_id, COALESCE(rail_id, ''), kind)"
            " DO UPDATE SET daily_limit_minor = EXCLUDED.daily_limit_minor,"
            " per_txn_max_minor = EXCLUDED.per_txn_max_minor, updated_at = now()"
            " RETURNING id::text AS id, rail_id, kind, daily_limit_minor,"
            " per_txn_max_minor",
            merchantId,
            railId.empty() ? std::optional<std::string>{}
                           : std::optional<std::string>{railId},
            kind,
            hasDaily ? std::optional<int64_t>{dailyLimitMinor}
                     : std::optional<int64_t>{},
            hasPerTxn ? std::optional<int64_t>{perTxnMaxMinor}
                      : std::optional<int64_t>{});
        Json::Value item;
        item["id"] = fieldStr(rows[0]["id"]);
        item["railId"] = rows[0]["rail_id"].isNull()
                             ? Json::nullValue
                             : Json::Value(fieldStr(rows[0]["rail_id"]));
        item["kind"] = fieldStr(rows[0]["kind"]);
        item["dailyLimitMinor"] =
            rows[0]["daily_limit_minor"].isNull()
                ? Json::nullValue
                : Json::Value(rows[0]["daily_limit_minor"].as<int64_t>());
        item["perTxnMaxMinor"] =
            rows[0]["per_txn_max_minor"].isNull()
                ? Json::nullValue
                : Json::Value(rows[0]["per_txn_max_minor"].as<int64_t>());
        co_return item;
    } catch (const ApiError&) {
        throw;
    } catch (const drogon::orm::DrogonDbException& e) {
        const std::string msg = e.base().what();
        if (msg.find("foreign key") != std::string::npos) {
            throw ApiError::badRequest("invalid_rail",
                                       "Unknown railId or merchantId");
        }
        LOG_ERROR << "upsertMerchantLimit failed: " << e.base().what();
        throw ApiError::unavailable("merchant_unavailable",
                                    "Merchant service unavailable");
    }
}

}  // namespace magmapay::merchants
