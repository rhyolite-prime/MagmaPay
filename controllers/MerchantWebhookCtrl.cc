#include "MerchantWebhookCtrl.h"
#include "../core/auth/Identity.h"
#include "../core/http/ApiEnvelope.h"
#include "../core/http/ServiceError.h"
#include "../core/webhooks/WebhookService.h"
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

std::string strField(const Json::Value& body, const char* key) {
    if (body.isMember(key) && body[key].isString()) return body[key].asString();
    return {};
}

std::vector<std::string> eventsField(const Json::Value& body) {
    std::vector<std::string> events;
    if (body.isMember("events") && body["events"].isArray()) {
        for (const auto& item : body["events"]) {
            if (item.isString()) events.push_back(item.asString());
        }
    } else if (body.isMember("events") && body["events"].isString()) {
        const std::string csv = body["events"].asString();
        std::size_t pos = 0;
        while (pos < csv.size()) {
            const std::size_t comma = csv.find(',', pos);
            const std::string one = csv.substr(
                pos, comma == std::string::npos ? std::string::npos
                                                : comma - pos);
            if (!one.empty()) events.push_back(one);
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }
    return events;
}

auth::IdentityCtx requireCtx(const drogon::HttpRequestPtr& req) {
    const auto ctx = auth::identityFromRequest(req);
    if (ctx.subjectId.empty()) {
        throw ApiError::unauthorized("unauthorized", "Authentication required");
    }
    return ctx;
}

int limitParam(const drogon::HttpRequestPtr& req) {
    const std::string v = req->getParameter("limit");
    if (v.empty()) return 50;
    try {
        return std::stoi(v);
    } catch (...) {
        return 50;
    }
}

}  // namespace

drogon::Task<drogon::HttpResponsePtr> MerchantWebhookCtrl::createSubscription(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        webhooks::SubscriptionInput input;
        input.merchantId = strField(body, "merchantId");
        input.url = strField(body, "url");
        input.description = strField(body, "description");
        input.events = eventsField(body);
        input.status = strField(body, "status");
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await webhooks::createSubscription(ctx, std::move(input), ip),
            drogon::k201Created);
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantWebhookCtrl::createSubscription failed: "
                  << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "webhook_unavailable", "Webhook service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantWebhookCtrl::listSubscriptions(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string merchantId = req->getParameter("merchant_id");
        co_return api::successResponse(
            co_await webhooks::listSubscriptions(ctx, merchantId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantWebhookCtrl::listSubscriptions failed: "
                  << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "webhook_unavailable", "Webhook service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantWebhookCtrl::updateSubscription(
    drogon::HttpRequestPtr req, std::string subscriptionId) {
    try {
        const auto ctx = requireCtx(req);
        const auto body = jsonBody(req);
        webhooks::SubscriptionPatch patch;
        patch.url = strField(body, "url");
        patch.description = strField(body, "description");
        patch.events = eventsField(body);
        patch.status = strField(body, "status");
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(co_await webhooks::updateSubscription(
            ctx, subscriptionId, std::move(patch), ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantWebhookCtrl::updateSubscription failed: "
                  << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "webhook_unavailable", "Webhook service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantWebhookCtrl::pingSubscription(
    drogon::HttpRequestPtr req, std::string subscriptionId) {
    try {
        const auto ctx = requireCtx(req);
        co_return api::successResponse(
            co_await webhooks::pingSubscription(ctx, subscriptionId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantWebhookCtrl::pingSubscription failed: "
                  << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "webhook_unavailable", "Webhook service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantWebhookCtrl::listDeliveries(
    drogon::HttpRequestPtr req) {
    try {
        const auto ctx = requireCtx(req);
        const std::string subscriptionId =
            req->getParameter("subscription_id");
        const std::string status = req->getParameter("status");
        const int limit = limitParam(req);
        const std::string cursorTs = req->getParameter("cursor_ts");
        const std::string cursorId = req->getParameter("cursor_id");
        co_return api::successResponse(co_await webhooks::listDeliveries(
            ctx, subscriptionId, status, limit, cursorTs, cursorId));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantWebhookCtrl::listDeliveries failed: "
                  << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "webhook_unavailable", "Webhook service unavailable"));
    }
}

drogon::Task<drogon::HttpResponsePtr> MerchantWebhookCtrl::replayDelivery(
    drogon::HttpRequestPtr req, std::string deliveryId) {
    try {
        const auto ctx = requireCtx(req);
        const std::string ip = req->getPeerAddr().toIp();
        co_return api::successResponse(
            co_await webhooks::replayDelivery(ctx, deliveryId, ip));
    } catch (const ApiError& e) {
        co_return api::errorResponse(e);
    } catch (const std::exception& e) {
        LOG_ERROR << "MerchantWebhookCtrl::replayDelivery failed: "
                  << e.what();
        co_return api::errorResponse(ApiError::unavailable(
            "webhook_unavailable", "Webhook service unavailable"));
    }
}

}  // namespace magmapay
