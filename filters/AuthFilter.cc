#include "AuthFilter.h"
#include "../core/auth/AuthService.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include <drogon/drogon.h>

namespace magmapay {
namespace {

void deny(const drogon::FilterCallback& callback, const ApiError& err) {
    callback(api::errorResponse(err));
}

std::string cookieValue(const drogon::HttpRequestPtr& req, const std::string& name) {
    const std::string header = req->getHeader("Cookie");
    std::size_t pos = 0;
    while (pos < header.size()) {
        const auto semi = header.find(';', pos);
        const std::string pair = header.substr(
            pos, semi == std::string::npos ? std::string::npos : semi - pos);
        const auto eq = pair.find('=');
        if (eq != std::string::npos) {
            std::string key = pair.substr(0, eq);
            while (!key.empty() && key.back() == ' ') key.pop_back();
            while (!key.empty() && key.front() == ' ') key.erase(key.begin());
            if (key == name) return pair.substr(eq + 1);
        }
        if (semi == std::string::npos) break;
        pos = semi + 1;
    }
    return {};
}

std::string bearerToken(const drogon::HttpRequestPtr& req) {
    auto header = req->getHeader("Authorization");
    if (header.empty()) header = req->getHeader("authorization");
    if (header.compare(0, 7, "Bearer ") == 0 && header.size() > 7) {
        return header.substr(7);
    }
    // BFF-held session cookie (Phase 5 portal): same JWT, cookie transport.
    return cookieValue(req, "mp_session");
}

}  // namespace

void AuthFilter::doFilter(const drogon::HttpRequestPtr& req,
                          drogon::FilterCallback&& fcb,
                          drogon::FilterChainCallback&& fccb) {
    if (req->getMethod() == drogon::Options) {
        fccb();
        return;
    }
    // Only a freshly resolved identity may authorize this request; drop any
    // mp_* attributes that might have been left by another filter.
    for (const char* key : {"mp_realm", "mp_subject_type", "mp_subject_id",
                            "mp_merchant_id", "mp_merchant_code", "mp_email",
                            "mp_role", "mp_totp_enrolled"}) {
        req->attributes()->erase(key);
    }
    const std::string token = bearerToken(req);
    if (token.empty()) {
        deny(fcb, ApiError::unauthorized("unauthorized",
                                         "Authentication required"));
        return;
    }
    auth::Claims claims;
    try {
        claims = auth::verifyToken(token);
    } catch (const ApiError& e) {
        deny(fcb, e);
        return;
    }
    auto callback = std::move(fcb);
    auto next = std::move(fccb);
    drogon::async_run([request = req, claims = std::move(claims),
                       callback = std::move(callback),
                       next = std::move(next)]() -> drogon::Task<void> {
        try {
            const auto ctx = co_await auth::resolveSubject(claims);
            request->attributes()->insert("mp_realm", ctx.realm);
            request->attributes()->insert("mp_subject_type", ctx.subjectType);
            request->attributes()->insert("mp_subject_id", ctx.subjectId);
            request->attributes()->insert("mp_merchant_id", ctx.merchantId);
            request->attributes()->insert("mp_merchant_code", ctx.merchantCode);
            request->attributes()->insert("mp_email", ctx.email);
            request->attributes()->insert("mp_role", ctx.role);
            request->attributes()->insert(
                "mp_totp_enrolled",
                ctx.totpEnrolled ? std::string("1") : std::string("0"));
            next();
        } catch (const ApiError& e) {
            deny(callback, e);
        } catch (const std::exception& e) {
            LOG_ERROR << "AuthFilter resolution failed: " << e.what();
            deny(callback,
                 ApiError::unavailable("auth_unavailable",
                                       "Authentication service unavailable"));
        }
    });
}

}  // namespace magmapay
