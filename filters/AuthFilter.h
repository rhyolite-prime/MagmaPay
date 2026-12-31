#pragma once

#include <drogon/HttpFilter.h>

namespace magmapay {

// Verifies the portal JWT (Authorization: Bearer, or the mp_session cookie
// set by the Nuxt BFF), then re-resolves the subject against the database:
// the user must still be active (merchant active too) and, when policy
// requires TOTP, the token must carry mfa:true. Populates mp_* request
// attributes consumed by TenantFilter and controllers. (Phase 1)
class AuthFilter : public drogon::HttpFilter<AuthFilter> {
public:
    void doFilter(const drogon::HttpRequestPtr& req,
                  drogon::FilterCallback&& fcb,
                  drogon::FilterChainCallback&& fccb) override;
};

}  // namespace magmapay
