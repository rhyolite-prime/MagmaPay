#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <optional>
#include <string>

namespace magmapay::beneficiaries {

// Ghana MSISDN validation/normalisation (FR-5.2): accepts 0XXXXXXXXX,
// 233XXXXXXXXX and +233XXXXXXXXX (spaces/dashes ignored); the 2-digit
// network prefix must belong to a known GH network. On success `normalized`
// is "233" + national number and `network` is mtn|vodafone|airteltigo.
bool normalizeMsisdn(const std::string& raw, std::string& normalized,
                     std::string& network);

// Bank account: spaces/dashes stripped, 8-20 digits. Returns the cleaned
// account number or "" when invalid.
std::string normalizeBankAccount(const std::string& raw);

struct Beneficiary {
    std::string id;
    std::string merchantId;
    std::string name;
    std::string type;            // bank|wallet|internal
    std::string destinationRef;  // account no / normalized MSISDN / merchant_code
    std::string network;
    std::string bankCode;
    std::string alias;
    std::string status;
};

drogon::Task<Json::Value> createBeneficiary(const auth::IdentityCtx& ctx,
                                            Beneficiary input);
drogon::Task<Json::Value> listBeneficiaries(const auth::IdentityCtx& ctx,
                                            const std::string& merchantIdParam,
                                            int limit, const std::string& cursorTs,
                                            const std::string& cursorId);
drogon::Task<Json::Value> getBeneficiary(const auth::IdentityCtx& ctx,
                                         const std::string& beneficiaryId);
// Soft-delete: status -> disabled (payouts to it are then rejected).
drogon::Task<Json::Value> disableBeneficiary(const auth::IdentityCtx& ctx,
                                             const std::string& beneficiaryId);

// Loads an active beneficiary owned by the merchant (for payout dispatch).
drogon::Task<std::optional<Beneficiary>> findActive(
    const std::string& merchantId, const std::string& beneficiaryId);

}  // namespace magmapay::beneficiaries
