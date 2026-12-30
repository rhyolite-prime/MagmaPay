#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace magmapay::compliance {

// Pure KYC policy (FR-2.2/2.3/2.4): required documents per tier and the
// default transaction limits a tier carries (FR-2.4 risk tiering). Kept
// Drogon-free for unit testing; the DB services layer workflow on top.

std::vector<std::string> requiredDocumentsForTier(const std::string& tier);
bool validKycTier(const std::string& tier);
bool validKycDocumentType(const std::string& docType);

struct TierLimits {
    int64_t perTxnMaxMinor = 0;  // 0 = unlimited
    int64_t dailyMinor = 0;      // 0 = unlimited
    int64_t balanceCapMinor = 0; // 0 = unlimited (informational, FR-2.4)
};

// Default limits for a merchant. Unapproved KYC (anything but "approved")
// is capped at the individual tier regardless of the declared tier — a
// registered company only gets company limits once its KYC is approved.
TierLimits tierLimitDefaults(const std::string& tier, bool kycApproved);

// Hard gate: money movement is refused while KYC is rejected/suspended.
// Draft/submitted/under-review are allowed (tier-capped limits apply).
bool kycBlocksTransactions(const std::string& kycStatus);

}  // namespace magmapay::compliance
