#pragma once

// Shared provider HTTP plumbing for gateway adapters (Phase 2).
// One Drogon HttpClient call wrapped as a coroutine; provider error mapping
// to GatewayError lives here so adapters stay focused on their own payloads.

#include "GatewayTypes.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>
#include <utility>
#include <vector>

namespace magmapay::gateway::http {

struct ProviderResponse {
    int status = 0;
    std::string body;
    Json::Value json;
    bool has_json = false;
};

// Performs one JSON HTTP call against cfg.base_url (path is appended to any
// path prefix in base_url). Throws GatewayError on transport failure/timeout.
// Non-2xx responses are returned (not thrown) for caller inspection via
// throwForStatus().
drogon::Task<ProviderResponse> callJson(
    const GatewayConfig& cfg, const std::string& method, const std::string& path,
    const Json::Value* body,
    const std::vector<std::pair<std::string, std::string>>& headers);

// Maps a non-success provider response to a GatewayError and throws it:
// 401/403 -> auth_failed (terminal), 429/5xx -> provider_unavailable
// (retryable, router may fall back), other 4xx -> provider_rejected.
[[noreturn]] void throwForStatus(const std::string& gateway_id,
                                 const ProviderResponse& resp,
                                 const std::string& what);

// Returns resp.json when it is a JSON object; throws malformed_response else.
Json::Value requireObject(const ProviderResponse& resp,
                          const std::string& gateway_id);

// "" when key missing or not a string.
std::string jsonString(const Json::Value& obj, const char* key);

// Major-unit provider amount (decimal JSON number) -> minor units (pesewas).
int64_t majorToMinor(double major);

// Minor units -> major-unit decimal string for providers that want strings
// (MTN MoMo amounts, e.g. 1050 -> "10.50").
std::string minorToMajorString(int64_t minor);

// Percent-encodes one URL path segment / query value.
std::string urlEncode(const std::string& raw);

}  // namespace magmapay::gateway::http
