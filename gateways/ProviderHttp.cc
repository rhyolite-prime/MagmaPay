#include "ProviderHttp.h"
#include <drogon/HttpClient.h>
#include <drogon/HttpRequest.h>
#include <algorithm>
#include <cmath>
#include <coroutine>

namespace magmapay::gateway::http {
namespace {

// Callback-style Drogon send wrapped as an awaitable (same lifetime pattern
// as core/db CommitTransaction: the temporary lives until the co_await
// expression completes, which is after resume).
struct SendAwaitable {
    drogon::HttpClientPtr client;
    drogon::HttpRequestPtr request;
    double timeout_seconds = 10.0;
    drogon::ReqResult result = drogon::ReqResult::BadResponse;
    drogon::HttpResponsePtr response;

    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) {
        client->sendRequest(
            request,
            [this, h](drogon::ReqResult r, const drogon::HttpResponsePtr& resp) {
                result = r;
                response = resp;
                h.resume();
            },
            timeout_seconds);
    }
    void await_resume() const noexcept {}
};

struct BaseUrlParts {
    bool use_ssl = true;
    std::string authority;  // host[:port]
    std::string prefix;     // path prefix, usually ""
};

BaseUrlParts splitBaseUrl(const std::string& base_url) {
    BaseUrlParts parts;
    std::string rest = base_url;
    const auto scheme_end = rest.find("://");
    if (scheme_end != std::string::npos) {
        parts.use_ssl = rest.compare(0, scheme_end, "https") == 0;
        rest = rest.substr(scheme_end + 3);
    }
    const auto slash = rest.find('/');
    if (slash == std::string::npos) {
        parts.authority = rest;
    } else {
        parts.authority = rest.substr(0, slash);
        parts.prefix = rest.substr(slash);
        // Trim trailing slash(es) so prefix+path joins cleanly.
        while (!parts.prefix.empty() && parts.prefix.back() == '/') {
            parts.prefix.pop_back();
        }
    }
    return parts;
}

}  // namespace

drogon::Task<ProviderResponse> callJson(
    const GatewayConfig& cfg, const std::string& method, const std::string& path,
    const Json::Value* body,
    const std::vector<std::pair<std::string, std::string>>& headers) {
    if (cfg.base_url.empty()) {
        throw GatewayError("gateway_not_configured",
                           cfg.type + ": base_url is empty", /*retryable=*/true);
    }
    const auto parts = splitBaseUrl(cfg.base_url);
    // URL-form factory: resolves DNS and parses host[:port]. The
    // (ip, port) overload would treat `use_ssl` as the port and only
    // accepts numeric IPs.
    auto client = drogon::HttpClient::newHttpClient(
        std::string(parts.use_ssl ? "https://" : "http://") + parts.authority);

    auto req = drogon::HttpRequest::newHttpRequest();
    if (method == "POST") {
        req->setMethod(drogon::Post);
    } else if (method == "PUT") {
        req->setMethod(drogon::Put);
    } else {
        req->setMethod(drogon::Get);
    }
    req->setPath(parts.prefix + path);
    for (const auto& [key, value] : headers) {
        req->addHeader(key.c_str(), value.c_str());
    }
    if (body != nullptr) {
        req->setContentTypeCode(drogon::CT_APPLICATION_JSON);
        Json::StreamWriterBuilder builder;
        builder["indentation"] = "";
        req->setBody(Json::writeString(builder, *body));
    }

    SendAwaitable send{std::move(client), req,
                       std::max(1.0, cfg.timeout_ms / 1000.0)};
    co_await send;
    if (send.result != drogon::ReqResult::Ok || !send.response) {
        const bool timeout = send.result == drogon::ReqResult::Timeout;
        throw GatewayError(timeout ? "timeout" : "provider_unavailable",
                           cfg.type + ": transport failure (" +
                               std::to_string(static_cast<int>(send.result)) + ")",
                           /*retryable=*/true);
    }
    ProviderResponse out;
    out.status = static_cast<int>(send.response->getStatusCode());
    out.body = send.response->getBody();
    if (auto json = send.response->getJsonObject()) {
        out.json = *json;
        out.has_json = true;
    }
    co_return out;
}

[[noreturn]] void throwForStatus(const std::string& gateway_id,
                                 const ProviderResponse& resp,
                                 const std::string& what) {
    std::string message;
    std::string provider_code;
    if (resp.has_json && resp.json.isObject()) {
        message = jsonString(resp.json, "message");
        if (message.empty()) message = jsonString(resp.json, "error");
        provider_code = jsonString(resp.json, "code");
        if (provider_code.empty() && resp.json.isMember("status") &&
            resp.json["status"].isIntegral()) {
            provider_code = std::to_string(resp.json["status"].asInt64());
        }
    }
    if (message.empty()) {
        message = gateway_id + ": " + what + " failed with HTTP " +
                  std::to_string(resp.status);
    }
    if (resp.status == 401 || resp.status == 403) {
        throw GatewayError("auth_failed", message, false, resp.status, provider_code);
    }
    if (resp.status == 429 || resp.status >= 500) {
        throw GatewayError("provider_unavailable", message, true, resp.status,
                           provider_code);
    }
    throw GatewayError("provider_rejected", message, false, resp.status, provider_code);
}

Json::Value requireObject(const ProviderResponse& resp,
                          const std::string& gateway_id) {
    if (!resp.has_json || !resp.json.isObject()) {
        throw GatewayError("malformed_response",
                           gateway_id + ": provider returned a non-object body",
                           false, resp.status);
    }
    return resp.json;
}

std::string jsonString(const Json::Value& obj, const char* key) {
    if (obj.isObject() && obj.isMember(key) && obj[key].isString()) {
        return obj[key].asString();
    }
    return {};
}

int64_t majorToMinor(double major) {
    return static_cast<int64_t>(std::llround(major * 100.0));
}

std::string minorToMajorString(int64_t minor) {
    const bool negative = minor < 0;
    const int64_t absMinor = negative ? -minor : minor;
    std::string out = std::to_string(absMinor / 100) + ".";
    const int64_t frac = absMinor % 100;
    if (frac < 10) out.push_back('0');
    out += std::to_string(frac);
    return negative ? "-" + out : out;
}

std::string urlEncode(const std::string& raw) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : raw) {
        const bool unreserved =
            (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0f]);
        }
    }
    return out;
}

}  // namespace magmapay::gateway::http
