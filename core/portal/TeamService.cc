#include "TeamService.h"
#include "../auth/Crypto.h"
#include "../auth/PasswordHasher.h"
#include "../audit/AuditService.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>

namespace magmapay::portal {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

bool isUniqueViolation(const drogon::orm::DrogonDbException& e) {
    const std::string msg = e.base().what();
    return msg.find("duplicate key") != std::string::npos ||
           msg.find("unique") != std::string::npos;
}

std::string normalizeLower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool validRole(const std::string& role) {
    return role == "admin" || role == "finance" || role == "developer" ||
           role == "staff" || role == "viewer";
}

bool validStatus(const std::string& status) {
    return status == "invited" || status == "active" ||
           status == "disabled" || status == "locked";
}

// Tenant scope + admin gate shared by all team endpoints.
std::string teamMerchantScope(const auth::IdentityCtx& ctx,
                              const std::string& overrideId) {
    if (ctx.isMerchant()) {
        if (!overrideId.empty() && overrideId != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden", "Merchants can only manage their own team");
        }
        if (ctx.role != "admin") {
            throw ApiError::forbidden(
                "forbidden", "Only merchant admins can manage the team");
        }
        return ctx.merchantId;
    }
    if (overrideId.empty()) {
        throw ApiError::badRequest(
            "merchant_id_required", "merchant_id is required");
    }
    return overrideId;
}

Json::Value userToJson(const drogon::orm::Row& row) {
    Json::Value j;
    j["id"] = fieldStr(row["id"]);
    j["merchantId"] = fieldStr(row["merchant_id"]);
    j["email"] = fieldStr(row["email"]);
    j["role"] = fieldStr(row["role"]);
    j["status"] = fieldStr(row["status"]);
    j["totpEnrolled"] = !row["totp_enrolled_at"].isNull();
    j["lastLoginAt"] = row["last_login_at"].isNull()
                           ? Json::nullValue
                           : Json::Value(fieldStr(row["last_login_at"]));
    j["createdAt"] = fieldStr(row["created_at"]);
    return j;
}

constexpr const char* kUserCols =
    "id::text AS id, merchant_id::text AS merchant_id, email, role, status,"
    " totp_enrolled_at::text AS totp_enrolled_at,"
    " last_login_at::text AS last_login_at, created_at::text AS created_at";

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Identity service unavailable");
    }
    return db;
}

}  // namespace

drogon::Task<Json::Value> listTeamUsers(const auth::IdentityCtx& ctx,
                                        const std::string& merchantIdOverride) {
    const std::string merchantId =
        teamMerchantScope(ctx, merchantIdOverride);
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        std::string("SELECT ") + kUserCols +
            " FROM merchant_user WHERE merchant_id = $1::uuid"
            " ORDER BY (role = 'admin') DESC, created_at ASC",
        merchantId);
    Json::Value out(Json::arrayValue);
    for (const auto& row : rows) out.append(userToJson(row));
    co_return out;
}

drogon::Task<Json::Value> createTeamUser(const auth::IdentityCtx& ctx,
                                         TeamUserInput input) {
    const std::string merchantId =
        teamMerchantScope(ctx, input.merchantId);
    input.email = normalizeLower(std::move(input.email));
    if (input.email.find('@') == std::string::npos) {
        throw ApiError::badRequest("invalid_email", "email must be an email");
    }
    if (input.role.empty()) input.role = "staff";
    if (!validRole(input.role)) {
        throw ApiError::badRequest("invalid_role", "Unknown team role");
    }
    Json::Value out;
    std::string password = input.password;
    if (password.empty()) {
        password = crypto::randomHex(9);  // 18 chars, returned once
        out["temporaryPassword"] = password;
    } else if (password.size() < 8) {
        throw ApiError::badRequest(
            "weak_password", "password must be at least 8 characters");
    }
    const std::string passwordHash = auth::hashPassword(password);
    auto db = requireDb();
    try {
        auto rows = co_await db->execSqlCoro(
            std::string("INSERT INTO merchant_user"
                        " (merchant_id, email, role, status, password_hash)"
                        " VALUES ($1::uuid, $2, $3, 'active', $4) RETURNING ") +
                kUserCols,
            merchantId, input.email, input.role, passwordHash);
        Json::Value user = userToJson(rows[0]);
        if (out.isMember("temporaryPassword"))
            user["temporaryPassword"] = out["temporaryPassword"];
        {
            audit::AuditRecord rec = audit::forIdentity(
                ctx, "team.member.create", "merchant_user",
                user["id"].asString());
            Json::Value after = user;
            after.removeMember("temporaryPassword");  // never audit secrets
            rec.afterState = after;
            rec.merchantId = merchantId;
            co_await audit::record(db, rec);
        }
        co_return user;
    } catch (const drogon::orm::DrogonDbException& e) {
        if (isUniqueViolation(e)) {
            throw ApiError::conflict(
                "team_member_exists",
                "A team member with this email already exists");
        }
        LOG_ERROR << "createTeamUser failed: " << e.base().what();
        throw ApiError::unavailable("auth_unavailable",
                                    "Team service unavailable");
    }
}

drogon::Task<Json::Value> updateTeamUser(const auth::IdentityCtx& ctx,
                                         const std::string& userId,
                                         const std::string& role,
                                         const std::string& status) {
    // Scope check only (any merchant id override is rejected for merchants
    // by the user lookup below); admin gate applies to mutations.
    if (ctx.isMerchant() && ctx.role != "admin") {
        throw ApiError::forbidden(
            "forbidden", "Only merchant admins can manage the team");
    }
    if (!role.empty() && !validRole(role)) {
        throw ApiError::badRequest("invalid_role", "Unknown team role");
    }
    if (!status.empty() && !validStatus(status)) {
        throw ApiError::badRequest("invalid_status", "Unknown user status");
    }
    if (role.empty() && status.empty()) {
        throw ApiError::badRequest("invalid_request",
                                   "role or status is required");
    }
    auto db = requireDb();
    auto existing = co_await db->execSqlCoro(
        std::string("SELECT ") + kUserCols +
            " FROM merchant_user WHERE id = $1::uuid",
        userId);
    if (existing.empty()) {
        throw ApiError::notFound("team_member_not_found", "Team member not found");
    }
    if (ctx.isMerchant() &&
        fieldStr(existing[0]["merchant_id"]) != ctx.merchantId) {
        throw ApiError::forbidden(
            "forbidden", "Merchants can only manage their own team");
    }
    const std::string merchantId = fieldStr(existing[0]["merchant_id"]);
    const std::string currentRole = fieldStr(existing[0]["role"]);
    const std::string currentStatus = fieldStr(existing[0]["status"]);

    const bool stripsAdmin =
        currentRole == "admin" && currentStatus == "active" &&
        ((!role.empty() && role != "admin") ||
         (!status.empty() && status != "active"));
    if (stripsAdmin) {
        if (userId == ctx.subjectId) {
            throw ApiError::conflict(
                "cannot_modify_self",
                "You cannot demote or disable your own admin account");
        }
        auto admins = co_await db->execSqlCoro(
            "SELECT count(*)::bigint AS n FROM merchant_user"
            " WHERE merchant_id = $1::uuid AND role = 'admin'"
            " AND status = 'active'",
            merchantId);
        const int64_t n =
            admins.empty() ? 0 : admins[0]["n"].as<int64_t>();
        if (n <= 1) {
            throw ApiError::conflict(
                "last_admin",
                "Cannot remove the merchant's last active admin");
        }
    }

    auto rows = co_await db->execSqlCoro(
        std::string("UPDATE merchant_user SET"
                    " role = CASE WHEN $2 = '' THEN role ELSE $2 END,"
                    " status = CASE WHEN $3 = '' THEN status ELSE $3 END"
                    " WHERE id = $1::uuid RETURNING ") +
            kUserCols,
        userId, role, status);
    {
        audit::AuditRecord rec = audit::forIdentity(
            ctx, "team.member.update", "merchant_user", userId);
        rec.beforeState = userToJson(existing[0]);
        rec.afterState = userToJson(rows[0]);
        rec.merchantId = merchantId;
        co_await audit::record(db, rec);
    }
    co_return userToJson(rows[0]);
}

drogon::Task<Json::Value> resetTeamUserTotp(const auth::IdentityCtx& ctx,
                                            const std::string& userId) {
    if (ctx.isMerchant() && ctx.role != "admin") {
        throw ApiError::forbidden(
            "forbidden", "Only merchant admins can manage the team");
    }
    auto db = requireDb();
    auto existing = co_await db->execSqlCoro(
        std::string("SELECT ") + kUserCols +
            " FROM merchant_user WHERE id = $1::uuid",
        userId);
    if (existing.empty()) {
        throw ApiError::notFound("team_member_not_found", "Team member not found");
    }
    if (ctx.isMerchant() &&
        fieldStr(existing[0]["merchant_id"]) != ctx.merchantId) {
        throw ApiError::forbidden(
            "forbidden", "Merchants can only manage their own team");
    }
    co_await db->execSqlCoro(
        "DELETE FROM user_totp_credential"
        " WHERE subject_type = 'merchant_user' AND subject_id = $1::uuid",
        userId);
    // Phase 8: also invalidate pending challenges and revoke sessions.
    co_await db->execSqlCoro(
        "DELETE FROM user_totp_challenge"
        " WHERE subject_type = 'merchant_user' AND subject_id = $1::uuid",
        userId);
    auto rows = co_await db->execSqlCoro(
        std::string("UPDATE merchant_user SET totp_enrolled_at = NULL,"
                    " session_version = session_version + 1"
                    " WHERE id = $1::uuid RETURNING ") +
            kUserCols,
        userId);
    {
        audit::AuditRecord rec = audit::forIdentity(
            ctx, "team.member.totp_reset", "merchant_user", userId);
        rec.beforeState = userToJson(existing[0]);
        rec.afterState = userToJson(rows[0]);
        rec.merchantId = fieldStr(existing[0]["merchant_id"]);
        co_await audit::record(db, rec);
    }
    co_return userToJson(rows[0]);
}

}  // namespace magmapay::portal
