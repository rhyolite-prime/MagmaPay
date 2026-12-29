#include "GatewayAdapter.h"

namespace magmapay::gateway {

std::string GatewayAdapter::resolveSecret(const std::string& key) const {
    // TODO (Phase 2): fetch from Vault / cloud KMS using `key` as the reference.
    // Never log the resolved secret. Returns empty in this stub.
    (void)key;
    return {};
}

}  // namespace magmapay::gateway
