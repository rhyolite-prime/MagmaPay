#include "TenantFilter.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"

namespace magmapay {

void TenantFilter::doFilter(const drogon::HttpRequestPtr& req,
                            drogon::FilterCallback&& fcb,
                            drogon::FilterChainCallback&& fccb) {
    if (req->getMethod() == drogon::Options) {
        fccb();
        return;
    }
    const auto id = auth::identityFromRequest(req);
    if (id.subjectId.empty()) {
        // AuthFilter did not run (route misconfiguration) — fail closed.
        fcb(api::errorResponse(ApiError::unauthorized(
            "unauthorized", "Authentication required")));
        return;
    }
    if (id.isMerchant() && id.merchantId.empty()) {
        fcb(api::errorResponse(ApiError::forbidden(
            "forbidden", "Merchant context is required")));
        return;
    }
    fccb();
}

}  // namespace magmapay
