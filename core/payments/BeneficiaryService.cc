#include "BeneficiaryService.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <cctype>

namespace magmapay::beneficiaries {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

std::string stripSeparators(const std::string& raw) {
    std::string out;
    for (char c : raw) {
        if (c == ' ' || c == '-') continue;
        out.push_back(c);
    }
    return out;
}

bool allDigits(const std::string& s) {
    if (s.empty()) return false;
    for (unsigned char c : s) {
        if (!std::isdigit(c)) return false;
    }
    return true;
}

std::string networkForPrefix(const std::string& prefix2) {
    if (prefix2 == "24" || prefix2 == "25" || prefix2 == "29" || prefix2 == "53" ||
        prefix2 == "54" || prefix2 == "55" || prefix2 == "59")
        return "mtn";
    if (prefix2 == "20" || prefix2 == "50") return "vodafone";
    if (prefix2 == "26" || prefix2 == "27" || prefix2 == "56" || prefix2 == "57")
        return "airteltigo";
    return "";
}

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("beneficiary_unavailable",
                                    "Beneficiary service unavailable");
    }
    return db;
}

constexpr const char* kBeneficiaryCols =
    "id::text AS id, merchant_id::text AS merchant_id, name, type,"
    " destination_ref, network, bank_code, alias, status,"
    " created_at::text AS created_at";

Beneficiary rowToBeneficiary(const drogon::orm::Row& row) {
    Beneficiary b;
    b.id = fieldStr(row["id"]);
    b.merchantId = fieldStr(row["merchant_id"]);
    b.name = fieldStr(row["name"]);
    b.type = fieldStr(row["type"]);
    b.destinationRef = fieldStr(row["destination_ref"]);
    b.network = fieldStr(row["network"]);
    b.bankCode = fieldStr(row["bank_code"]);
    b.alias = fieldStr(row["alias"]);
    b.status = fieldStr(row["status"]);
    return b;
}

Json::Value toJson(const Beneficiary& b) {
    Json::Value j;
    j["id"] = b.id;
    j["merchantId"] = b.merchantId;
    j["name"] = b.name;
    j["type"] = b.type;
    j["destinationRef"] = b.destinationRef;
    j["network"] = b.network;
    j["bankCode"] = b.bankCode;
    j["alias"] = b.alias;
    j["status"] = b.status;
    return j;
}

std::string resolveMerchant(const auth::IdentityCtx& ctx,
                            const std::string& requested) {
    if (ctx.isMerchant()) return ctx.merchantId;
    return requested;
}

}  // namespace

bool normalizeMsisdn(const std::string& raw, std::string& normalized,
                     std::string& network) {
    std::string digits = stripSeparators(raw);
    if (!digits.empty() && digits[0] == '+') digits = digits.substr(1);
    if (!allDigits(digits)) return false;
    std::string national;
    if (digits.size() == 12 && digits.rfind("233", 0) == 0) {
        national = digits.substr(3);
    } else if (digits.size() == 10 && digits[0] == '0') {
        national = digits.substr(1);
    } else {
        return false;
    }
    network = networkForPrefix(national.substr(0, 2));
    if (network.empty()) return false;
    normalized = "233" + national;
    return true;
}

std::string normalizeBankAccount(const std::string& raw) {
    const std::string digits = stripSeparators(raw);
    if (!allDigits(digits)) return "";
    if (digits.size() < 8 || digits.size() > 20) return "";
    return digits;
}

drogon::Task<Json::Value> createBeneficiary(const auth::IdentityCtx& ctx,
                                            Beneficiary input) {
    const std::string merchantId = resolveMerchant(ctx, input.merchantId);
    if (merchantId.empty()) {
        throw ApiError::badRequest("merchant_required",
                                   "merchantId is required for platform operators");
    }
    if (input.name.empty() || input.name.size() > 120) {
        throw ApiError::badRequest("invalid_beneficiary",
                                   "name is required (max 120 chars)");
    }
    auto db = requireDb();
    try {
        if (input.type == "wallet") {
            std::string normalized, network;
            if (!normalizeMsisdn(input.destinationRef, normalized, network)) {
                throw ApiError::badRequest(
                    "invalid_beneficiary",
                    "destinationRef is not a valid Ghana mobile-money number");
            }
            input.destinationRef = normalized;
            input.network = network;  // derived prefix wins
            input.bankCode.clear();
        } else if (input.type == "bank") {
            const std::string account = normalizeBankAccount(input.destinationRef);
            if (account.empty()) {
                throw ApiError::badRequest(
                    "invalid_beneficiary",
                    "destinationRef must be a bank account number (8-20 digits)");
            }
            if (input.bankCode.size() < 2 || input.bankCode.size() > 10 ||
                input.bankCode.find_first_not_of(
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") !=
                    std::string::npos) {
                throw ApiError::badRequest("invalid_beneficiary",
                                           "bankCode is required (2-10 alphanumerics)");
            }
            input.destinationRef = account;
            input.network.clear();
        } else if (input.type == "internal") {
            std::string code;
            for (char c : input.destinationRef) {
                if (c != ' ') code.push_back(static_cast<char>(std::tolower(c)));
            }
            auto rows = co_await db->execSqlCoro(
                "SELECT id::text AS id FROM merchant"
                " WHERE merchant_code = $1 AND status = 'active'",
                code);
            if (rows.empty()) {
                throw ApiError::badRequest(
                    "invalid_beneficiary",
                    "destinationRef is not an active MagmaPay merchant code");
            }
            if (fieldStr(rows[0]["id"]) == merchantId) {
                throw ApiError::badRequest("invalid_beneficiary",
                                           "Cannot save yourself as a beneficiary");
            }
            input.destinationRef = code;
            input.network.clear();
            input.bankCode.clear();
        } else {
            throw ApiError::badRequest("invalid_beneficiary",
                                       "type must be bank, wallet or internal");
        }

        auto inserted = co_await db->execSqlCoro(
            std::string("INSERT INTO beneficiary (merchant_id, name, type,"
                        " destination_ref, network, bank_code, alias)"
                        " VALUES ($1::uuid, $2, $3, $4, $5, $6, $7) RETURNING ") +
                kBeneficiaryCols,
            merchantId, input.name, input.type, input.destinationRef,
            input.network, input.bankCode, input.alias);
        co_return toJson(rowToBeneficiary(inserted[0]));
    } catch (const ApiError&) {
        throw;
    } catch (const drogon::orm::DrogonDbException& e) {
        const std::string msg = e.base().what();
        if (msg.find("duplicate key") != std::string::npos ||
            msg.find("unique") != std::string::npos) {
            throw ApiError::conflict("beneficiary_exists",
                                     "This destination is already saved");
        }
        LOG_ERROR << "createBeneficiary failed: " << e.base().what();
        throw ApiError::unavailable("beneficiary_unavailable",
                                    "Beneficiary service unavailable");
    }
}

drogon::Task<Json::Value> listBeneficiaries(const auth::IdentityCtx& ctx,
                                            const std::string& merchantIdParam,
                                            int limit, const std::string& cursorTs,
                                            const std::string& cursorId) {
    if (limit < 1) limit = 1;
    if (limit > 200) limit = 200;
    const std::string merchantId = resolveMerchant(ctx, merchantIdParam);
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
            std::string("SELECT ") + kBeneficiaryCols +
                " FROM beneficiary"
                " WHERE ($1 = '' OR merchant_id = $1::uuid)"
                " AND ($2 = '' OR (created_at, id) < ($2::timestamptz, $3::uuid))"
                " ORDER BY created_at DESC, id DESC LIMIT $4",
            merchantId, cursorTsBind, cursorIdBind,
            static_cast<int64_t>(limit + 1));
        Json::Value items(Json::arrayValue);
        const bool hasMore = static_cast<int>(rows.size()) > limit;
        const int take = hasMore ? limit : static_cast<int>(rows.size());
        for (int i = 0; i < take; ++i) {
            items.append(toJson(rowToBeneficiary(rows[i])));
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
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "listBeneficiaries failed: " << e.what();
        throw ApiError::unavailable("beneficiary_unavailable",
                                    "Beneficiary service unavailable");
    }
}

drogon::Task<Json::Value> getBeneficiary(const auth::IdentityCtx& ctx,
                                         const std::string& beneficiaryId) {
    auto db = requireDb();
    try {
        const std::string scope =
            ctx.isMerchant() ? ctx.merchantId : std::string{};
        auto rows = co_await db->execSqlCoro(
            std::string("SELECT ") + kBeneficiaryCols +
                " FROM beneficiary WHERE id = $1::uuid"
                " AND ($2 = '' OR merchant_id = $2::uuid)",
            beneficiaryId, scope);
        if (rows.empty()) {
            throw ApiError::notFound("beneficiary_not_found",
                                     "Beneficiary not found");
        }
        co_return toJson(rowToBeneficiary(rows[0]));
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "getBeneficiary failed: " << e.what();
        throw ApiError::unavailable("beneficiary_unavailable",
                                    "Beneficiary service unavailable");
    }
}

drogon::Task<Json::Value> disableBeneficiary(const auth::IdentityCtx& ctx,
                                             const std::string& beneficiaryId) {
    auto db = requireDb();
    try {
        const std::string scope =
            ctx.isMerchant() ? ctx.merchantId : std::string{};
        auto rows = co_await db->execSqlCoro(
            std::string("UPDATE beneficiary SET status = 'disabled',"
                        " updated_at = now() WHERE id = $1::uuid"
                        " AND ($2 = '' OR merchant_id = $2::uuid) RETURNING ") +
                kBeneficiaryCols,
            beneficiaryId, scope);
        if (rows.empty()) {
            throw ApiError::notFound("beneficiary_not_found",
                                     "Beneficiary not found");
        }
        co_return toJson(rowToBeneficiary(rows[0]));
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception& e) {
        LOG_ERROR << "disableBeneficiary failed: " << e.what();
        throw ApiError::unavailable("beneficiary_unavailable",
                                    "Beneficiary service unavailable");
    }
}

drogon::Task<std::optional<Beneficiary>> findActive(
    const std::string& merchantId, const std::string& beneficiaryId) {
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        std::string("SELECT ") + kBeneficiaryCols +
            " FROM beneficiary WHERE id = $1::uuid AND merchant_id = $2::uuid"
            " AND status = 'active'",
        beneficiaryId, merchantId);
    if (rows.empty()) co_return std::nullopt;
    co_return rowToBeneficiary(rows[0]);
}

}  // namespace magmapay::beneficiaries
