#pragma once

#include <drogon/HttpFilter.h>

namespace magmapay {

// Presence gate for role-based access control (runs after AuthFilter):
// asserts an authenticated identity exists. Per-endpoint role lists are
// enforced in controllers via auth::requireRoles() (Identity.h), keeping
// route-level intent next to the handler. Rate limiting and idempotency are
// likewise enforced at the service layer in Phase 1 (DB-backed TOTP budgets,
// ledger idempotency keys) rather than as generic filters.
class RbacFilter : public drogon::HttpFilter<RbacFilter> {
public:
    void doFilter(const drogon::HttpRequestPtr& req,
                  drogon::FilterCallback&& fcb,
                  drogon::FilterChainCallback&& fccb) override;
};

}  // namespace magmapay
