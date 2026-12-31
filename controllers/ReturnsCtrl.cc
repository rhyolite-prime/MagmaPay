#include "ReturnsCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/compliance/ReturnsService.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include <drogon/drogon.h>

namespace magmapay {
namespace {

Json::Value jsonBody(const drogon::HttpRequestPtr& req) {
    auto body = req->getJsonObject();
    if (!body || !body->isObject()) {
        throw ApiError::badRequest("malformed_json",
                                   "Request body must be a JSON object");
    }
    return *body;
}

Json::Value optionalJsonBody(const drogon::HttpRequestPtr& req) {
    auto body = req->getJsonObject();
    if (!body || !body->isObject()) return Json::Value(Json::objectValue);
    return *body;
}

std::string strField(const Json::Value& body, const char* key) {
    if (body.isMember(key) && body[key].isString()) return body[key].asString();
    return {};
}

Json::Value objField(const Json::Value& body, const char* key) {
    if (body.isMember(key) && body[key].isObject()) return body[key];
    return Json::Value(Json::objectValue);
}

auth::IdentityCtx requireCtx(const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.subjectId.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
    return ctx;
}

std::string ipOf(const drogon::HttpRequestPtr& req) {
    return req->getPeerAddr().toIp();
}

drogon::HttpResponsePtr unavailable(const char* what) {
    LOG_ERROR << "ReturnsCtrl failed: " << what;
    return api::errorResponse(ApiError::unavailable(
        "returns_unavailable", "Returns service unavailable"));
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::listDefinitions(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::listReturnDefinitions(ctx));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::createDefinition(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        const int64_t version =
            body.isMember("version") && body["version"].isIntegral()
                ? body["version"].asInt64()
                : 1;
        co_return api::successResponse(
            co_await compliance::createReturnDefinition(
                ctx, strField(body, "code"), version, strField(body, "name"),
                strField(body, "recipient"), strField(body, "format"),
                strField(body, "cadence"), objField(body, "dueRule"),
                objField(body, "fieldMappings"), ipOf(req)),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::listReturns(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const bool overdue = req->getParameter("overdue") == "true";
        co_return api::successResponse(
            co_await compliance::listReturns(ctx, req->getParameter("status"),
                                             overdue));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::generate(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::generateReturn(
                ctx, strField(body, "definitionId"),
                strField(body, "periodStart"), strField(body, "periodEnd"),
                ipOf(req)),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::get(
    drogon::HttpRequestPtr req, std::string returnId) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await compliance::getReturn(ctx, returnId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::check(
    drogon::HttpRequestPtr req, std::string returnId) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(co_await compliance::transitionReturn(
            ctx, returnId, "check", "", "", ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::submit(
    drogon::HttpRequestPtr req, std::string returnId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = optionalJsonBody(req);
        co_return api::successResponse(co_await compliance::transitionReturn(
            ctx, returnId, "submit", "", strField(body, "note"), ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::acknowledge(
    drogon::HttpRequestPtr req, std::string returnId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        co_return api::successResponse(
            co_await compliance::transitionReturn(
                ctx, returnId, "acknowledge", strField(body, "reference"),
                strField(body, "note"), ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::reject(
    drogon::HttpRequestPtr req, std::string returnId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = optionalJsonBody(req);
        co_return api::successResponse(
            co_await compliance::transitionReturn(
                ctx, returnId, "reject", strField(body, "reference"),
                strField(body, "note"), ipOf(req)));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

drogon::Task<drogon::HttpResponsePtr> ReturnsCtrl::exportReturn(
    drogon::HttpRequestPtr req, std::string returnId) {
    try {
        const auto ctx = requireCtx(req);
        const Json::Value out =
            co_await compliance::exportReturn(ctx, returnId);
        if (out.isMember("csv") && out["csv"].isString()) {
            auto resp = drogon::HttpResponse::newHttpResponse();
            resp->setBody(out["csv"].asString());
            resp->setContentTypeCode(drogon::CT_TEXT_CSV);
            resp->setStatusCode(drogon::k200OK);
            co_return resp;
        }
        co_return api::successResponse(out);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        co_return unavailable(e.what());
    }
}

}  // namespace magmapay
