#include "GatewayAdapter.h"
#include <cctype>
#include <cstdlib>

namespace magmapay::gateway {

std::string GatewayAdapter::resolveSecret(const std::string& key) const {
    std::string envName = "MAGMAPAY_SECRET_";
    for (unsigned char c : key) {
        envName.push_back(std::isalnum(c) ? static_cast<char>(std::toupper(c)) : '_');
    }
    const char* value = std::getenv(envName.c_str());
    return value ? std::string(value) : std::string{};
}

void GatewayAdapter::requireSecret(const std::string& value,
                                   const std::string& what) const {
    if (value.empty()) {
        throw GatewayError("gateway_not_configured",
                           cfg_.type + ": " + what + " is not configured",
                           /*retryable=*/true);
    }
}

drogon::Task<bool> GatewayAdapter::probeHealth() {
    co_return !resolveSecret(cfg_.credential_ref).empty();
}

}  // namespace magmapay::gateway
