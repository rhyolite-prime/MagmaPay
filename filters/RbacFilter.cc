#include "RbacFilter.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"

namespace magmapay {

void RbacFilter::doFilter(const drogon::HttpRequestPtr& req,
                          drogon::FilterCallback&& fcb,
                          drogon::FilterChainCallback&& fccb) {
    if (req->getMethod() == drogon::Options) {
        fccb();
        return;
    }
    if (auth::identityFromRequest(req).subjectId.empty()) {
        fcb(api::errorResponse(ApiError::unauthorized(
            "unauthorized", "Authentication required")));
        return;
    }
    fccb();
}

}  // namespace magmapay
