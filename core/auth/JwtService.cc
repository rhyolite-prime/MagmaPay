#include "JwtService.h"
#include "Crypto.h"
#include <cstdlib>
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <chrono>
#include <stdexcept>

namespace magmapay::auth {
namespace {

struct JwtConfig {
    std::string key;
    std::string issuer;
    std::string audience;
    int expiresSeconds = 3600;
};

JwtConfig loadConfig() {
    JwtConfig cfg;
    try {
        const auto node = drogon::app().getCustomConfig()["JwtBearer"];
        if (!node.isObject()) throw std::runtime_error("missing JwtBearer config");
        if (node.isMember("JwtSecurityKey") && node["JwtSecurityKey"].isString())
            cfg.key = node["JwtSecurityKey"].asString();
        // Vault/KMS-injected override (Phase 8): env wins over config file.
        if (const char* env = std::getenv("MAGMAPAY_JWT_SECRET")) {
            if (*env != '\0') cfg.key = env;
        }
        if (node.isMember("JwtIssuer") && node["JwtIssuer"].isString())
            cfg.issuer = node["JwtIssuer"].asString();
        if (node.isMember("JwtAudience") && node["JwtAudience"].isString())
            cfg.audience = node["JwtAudience"].asString();
        if (node.isMember("JwtExpirationTime") && node["JwtExpirationTime"].isInt()) {
            const int v = node["JwtExpirationTime"].asInt();
            if (v > 0) cfg.expiresSeconds = v;
        }
    } catch (const ApiError&) {
        throw;
    } catch (const std::exception&) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
    if (cfg.key.empty() || cfg.issuer.empty()) {
        throw ApiError::unavailable("auth_unavailable",
                                    "Authentication service unavailable");
    }
    return cfg;
}

int64_t nowSeconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string stringify(const Json::Value& value) {
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    return Json::writeString(builder, value);
}

bool parseJson(const std::string& text, Json::Value& out) {
    Json::CharReaderBuilder builder;
    std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
    std::string errs;
    return reader->parse(text.data(), text.data() + text.size(), &out, &errs);
}

std::string claimString(const Json::Value& payload, const char* name) {
    if (payload.isMember(name) && payload[name].isString())
        return payload[name].asString();
    return {};
}

}  // namespace

IssuedToken issueToken(const IdentityCtx& identity, bool mfa) {
    const auto cfg = loadConfig();
    const int64_t now = nowSeconds();
    Json::Value header;
    header["alg"] = "HS256";
    header["typ"] = "JWT";
    Json::Value payload;
    payload["iss"] = cfg.issuer;
    if (!cfg.audience.empty()) payload["aud"] = cfg.audience;
    payload["sub"] = identity.subjectId;
    payload["realm"] = identity.realm;
    if (identity.isMerchant() && !identity.merchantId.empty())
        payload["merchant_id"] = identity.merchantId;
    if (!identity.email.empty()) payload["email"] = identity.email;
    if (!identity.role.empty()) payload["role"] = identity.role;
    payload["mfa"] = mfa;
    payload["iat"] = static_cast<Json::Int64>(now);
    payload["exp"] = static_cast<Json::Int64>(now + cfg.expiresSeconds);
    payload["jti"] = crypto::randomHex(16);
    payload["sv"] = identity.sessionVersion;

    const std::string signingInput =
        crypto::base64UrlEncode(stringify(header)) + "." +
        crypto::base64UrlEncode(stringify(payload));
    const std::string signature = crypto::hmacSha256(cfg.key, signingInput);
    return {signingInput + "." + crypto::base64UrlEncode(signature),
            cfg.expiresSeconds};
}

Claims verifyToken(const std::string& token) {
    const auto fail = []() -> Claims {
        throw ApiError::unauthorized("invalid_token",
                                     "Invalid or expired authentication token");
    };
    const auto cfg = loadConfig();
    const auto dot1 = token.find('.');
    if (dot1 == std::string::npos) return fail();
    const auto dot2 = token.find('.', dot1 + 1);
    if (dot2 == std::string::npos ||
        token.find('.', dot2 + 1) != std::string::npos) {
        return fail();
    }
    const std::string signingInput = token.substr(0, dot2);
    std::string givenSig;
    if (!crypto::base64UrlDecode(token.substr(dot2 + 1), givenSig)) return fail();
    const std::string expected = crypto::hmacSha256(cfg.key, signingInput);
    if (!crypto::constantTimeEquals(givenSig, expected)) return fail();

    std::string payloadBytes;
    if (!crypto::base64UrlDecode(token.substr(dot1 + 1, dot2 - dot1 - 1),
                                 payloadBytes)) {
        return fail();
    }
    Json::Value payload;
    if (!parseJson(payloadBytes, payload) || !payload.isObject()) return fail();
    if (!payload.isMember("exp") || !payload["exp"].isNumeric()) return fail();
    if (payload["exp"].asInt64() <= nowSeconds()) return fail();
    if (claimString(payload, "iss") != cfg.issuer) return fail();
    if (!cfg.audience.empty() && claimString(payload, "aud") != cfg.audience)
        return fail();

    Claims claims;
    claims.subjectId = claimString(payload, "sub");
    claims.realm = claimString(payload, "realm");
    claims.merchantId = claimString(payload, "merchant_id");
    claims.email = claimString(payload, "email");
    claims.role = claimString(payload, "role");
    claims.mfa = payload.isMember("mfa") && payload["mfa"].isBool() &&
                 payload["mfa"].asBool();
    claims.sessionVersion =
        payload.isMember("sv") && payload["sv"].isIntegral()
            ? static_cast<int>(payload["sv"].asInt())
            : 0;
    if (claims.subjectId.empty() ||
        (claims.realm != "merchant" && claims.realm != "platform")) {
        return fail();
    }
    return claims;
}

}  // namespace magmapay::auth
