#pragma once

#include <drogon/HttpFilter.h>

namespace magmapay {

// Tenant-scope gate (runs after AuthFilter): merchant-realm requests must
// carry a merchant_id; platform-realm requests are platform-scoped.
// Controllers derive tenant scope from these attributes only — client-
// supplied merchant_id values are never trusted (Spec §8.1).
class TenantFilter : public drogon::HttpFilter<TenantFilter> {
public:
    void doFilter(const drogon::HttpRequestPtr& req,
                  drogon::FilterCallback&& fcb,
                  drogon::FilterChainCallback&& fccb) override;
};

}  // namespace magmapay
