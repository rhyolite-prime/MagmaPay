#include "RbacFilter.h"
#include "../core/auth/ApiKeyService.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include <drogon/drogon.h>
#include <optional>
#include <string>

namespace magmapay {
namespace {

bool pathStartsWith(const std::string& path, const std::string& prefix) {
    if (path == prefix) return true;
    return path.size() > prefix.size() &&
           path.compare(0, prefix.size(), prefix) == 0 &&
           path[prefix.size()] == '/';
}

enum class Gate { kAllow, kDeny, kScope };

struct Decision {
    Gate gate = Gate::kDeny;
    std::string scope;
};

Decision allowScope(const char* scope) { return {Gate::kScope, scope}; }
Decision allowAny() { return {Gate::kAllow, {}}; }
Decision denyAll() { return {Gate::kDeny, {}}; }

// FR-8.3 scope map for API-key actors (JWT portal sessions are governed by
// roles in controllers instead). Default-deny: unlisted endpoints are not
// reachable with an API key at all.
Decision decideApiKey(const drogon::HttpRequestPtr& req) {
    const std::string path = req->getPath();
    const auto method = req->getMethod();
    const bool isGet = method == drogon::Get;
    const bool isPost = method == drogon::Post;
    const bool isMutate = isPost || method == drogon::Patch ||
                          method == drogon::Delete || method == drogon::Put;

    // Key/people/platform administration is portal-JWT only.
    if (pathStartsWith(path, "/v1/api-keys") ||
        pathStartsWith(path, "/v1/team") ||
        pathStartsWith(path, "/v1/reconciliation")) {
        return denyAll();
    }
    if (pathStartsWith(path, "/v1/auth")) {
        return (isGet && path == "/v1/auth/me") ? allowAny() : denyAll();
    }
    if (pathStartsWith(path, "/v1/settlement-policies")) {
        return isGet ? allowScope("read:settlements") : denyAll();
    }
    if (pathStartsWith(path, "/v1/settlements")) {
        if (path.find("/evaluate") != std::string::npos) return denyAll();
        return isGet ? allowScope("read:settlements") : denyAll();
    }
    if (pathStartsWith(path, "/v1/webhook-subscriptions")) {
        if (isGet) return allowScope("read:webhooks");
        if (isMutate) return allowScope("manage:webhooks");
        return denyAll();
    }
    if (pathStartsWith(path, "/v1/webhook-deliveries")) {
        if (isGet) return allowScope("read:webhooks");
        if (isPost) return allowScope("manage:webhooks");
        return denyAll();
    }
    if (pathStartsWith(path, "/v1/erp/export")) {
        return isGet ? allowScope("erp:export") : denyAll();
    }
    if (pathStartsWith(path, "/v1/erp/connections")) {
        if (isGet) return allowScope("erp:read");
        if (isMutate) return allowScope("erp:manage");
        return denyAll();
    }
    if (pathStartsWith(path, "/v1/erp")) return denyAll();
    if (pathStartsWith(path, "/v1/transactions")) {
        return isGet ? allowScope("read:transactions") : denyAll();
    }
    if (pathStartsWith(path, "/v1/payments")) {
        if (isGet) return allowScope("read:payments");
        if (isPost) return allowScope("write:payments");
        return denyAll();
    }
    if (pathStartsWith(path, "/v1/payouts")) {
        if (isGet) return allowScope("read:payouts");
        if (isPost) return allowScope("write:payouts");
        return denyAll();
    }
    if (pathStartsWith(path, "/v1/transfers")) {
        return isPost ? allowScope("write:transfers") : denyAll();
    }
    if (pathStartsWith(path, "/v1/beneficiaries")) {
        if (isGet) return allowScope("read:beneficiaries");
        if (isMutate) return allowScope("write:beneficiaries");
        return denyAll();
    }
    if (pathStartsWith(path, "/v1/balance")) {
        return isGet ? allowScope("read:balance") : denyAll();
    }
    if (pathStartsWith(path, "/v1/dashboard")) {
        return isGet ? allowScope("read:dashboard") : denyAll();
    }
    if (pathStartsWith(path, "/v1/statements")) {
        return isGet ? allowScope("read:statements") : denyAll();
    }
    if (pathStartsWith(path, "/v1/gateways")) {
        return isGet ? allowScope("read:gateways") : denyAll();
    }
    if (pathStartsWith(path, "/v1/reports")) {
        return isGet ? allowScope("read:reports") : denyAll();
    }
    if (pathStartsWith(path, "/v1/audit-log")) {
        return isGet ? allowScope("read:audit") : denyAll();
    }
    return denyAll();
}

}  // namespace

void RbacFilter::doFilter(const drogon::HttpRequestPtr& req,
                          drogon::FilterCallback&& fcb,
                          drogon::FilterChainCallback&& fccb) {
    if (req->getMethod() == drogon::Options) {
        fccb();
        return;
    }
    const auto id = auth::identityFromRequest(req);
    if (id.subjectId.empty()) {
        fcb(api::errorResponse(ApiError::unauthorized(
            "unauthorized", "Authentication required")));
        return;
    }
    if (!id.isApiKey()) {
        fccb();
        return;
    }
    const Decision decision = decideApiKey(req);
    if (decision.gate == Gate::kDeny) {
        fcb(api::errorResponse(ApiError::forbidden(
            "insufficient_scope",
            "API keys cannot call this endpoint")));
        return;
    }
    if (decision.gate == Gate::kScope &&
        !auth::apiKeyScopeAllows(id.apiKeyScopes, decision.scope)) {
        fcb(api::errorResponse(ApiError::forbidden(
            "insufficient_scope",
            "API key is missing required scope: " + decision.scope)));
        return;
    }
    fccb();
}

}  // namespace magmapay
