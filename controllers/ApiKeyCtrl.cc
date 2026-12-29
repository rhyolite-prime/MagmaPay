#include "ApiKeyCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include <drogon/drogon.h>

namespace magmapay {
namespace {

drogon::HttpResponsePtr notImplemented() {
    return api::errorResponse(
        drogon::k501NotImplemented, "not_implemented",
        "API keys arrive with the FR-8 key program; merchant JWT sessions "
        "are the only credential in this build");
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> ApiKeyCtrl::list(
    drogon::HttpRequestPtr req) {
    (void)req;
    co_return notImplemented();
}

drogon::Task<drogon::HttpResponsePtr> ApiKeyCtrl::create(
    drogon::HttpRequestPtr req) {
    (void)req;
    co_return notImplemented();
}

}  // namespace magmapay
