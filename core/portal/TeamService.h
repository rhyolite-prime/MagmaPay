#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::portal {

// Merchant team management (Phase 5, FR-9.9). All endpoints are merchant-
// admin (role "admin") or platform-operator actions; tenant scope is the
// actor's own merchant for merchant-realm callers, and explicit for
// platform callers. Accounts are created "active" with a password the
// admin hands over out of band (same pattern as merchant admin creation);
// login requires status "active", so there is no separate invite-accept
// step in v1.
struct TeamUserInput {
    std::string merchantId;  // platform callers only
    std::string email;
    std::string role;        // admin|finance|developer|staff|viewer
    std::string password;    // empty = generated, returned once
};

drogon::Task<Json::Value> listTeamUsers(const auth::IdentityCtx& ctx,
                                        const std::string& merchantIdOverride);

// Returns the user JSON; when the password was generated it is included
// once as "temporaryPassword".
drogon::Task<Json::Value> createTeamUser(const auth::IdentityCtx& ctx,
                                         TeamUserInput input);

// role/status empty = unchanged. Guards: cannot demote/disable yourself,
// cannot strip the merchant's last active admin.
drogon::Task<Json::Value> updateTeamUser(const auth::IdentityCtx& ctx,
                                         const std::string& userId,
                                         const std::string& role,
                                         const std::string& status);

// Clears the user's TOTP credential + enrollment marker; their next login
// re-runs enrollment. Returns the updated user JSON.
drogon::Task<Json::Value> resetTeamUserTotp(const auth::IdentityCtx& ctx,
                                            const std::string& userId);

}  // namespace magmapay::portal
