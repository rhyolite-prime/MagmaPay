#pragma once

#include <drogon/HttpResponse.h>
#include <json/json.h>
#include "ServiceError.h"

namespace magmapay::api {

// Standard MagmaPay API envelope (Spec §9): { data, error, meta }.
// Auth-financial responses are always no-store.
inline drogon::HttpResponsePtr successResponse(Json::Value data,
                                               drogon::HttpStatusCode status = drogon::k200OK) {
    Json::Value body;
    body["data"] = std::move(data);
    body["error"] = Json::nullValue;
    body["meta"] = Json::Value(Json::objectValue);
    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(status);
    resp->addHeader("Cache-Control", "no-store");
    return resp;
}

inline drogon::HttpResponsePtr errorResponse(const ApiError& err) {
    Json::Value error;
    error["code"] = err.code;
    error["message"] = err.message;
    Json::Value body;
    body["data"] = Json::nullValue;
    body["error"] = error;
    body["meta"] = Json::Value(Json::objectValue);
    auto resp = drogon::HttpResponse::newHttpJsonResponse(body);
    resp->setStatusCode(err.status);
    resp->addHeader("Cache-Control", "no-store");
    return resp;
}

inline drogon::HttpResponsePtr errorResponse(drogon::HttpStatusCode status,
                                             const std::string& code,
                                             const std::string& message) {
    return errorResponse(ApiError{status, code, message});
}

}  // namespace magmapay::api
