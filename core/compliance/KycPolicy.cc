#include "KycPolicy.h"

namespace magmapay::compliance {

bool validKycTier(const std::string& tier) {
    return tier == "individual" || tier == "sole_proprietor" ||
           tier == "registered_company";
}

bool validKycDocumentType(const std::string& docType) {
    return docType == "national_id" || docType == "passport" ||
           docType == "business_registration" ||
           docType == "tax_certificate" || docType == "proof_of_address" ||
           docType == "director_id" || docType == "beneficial_owner_id" ||
           docType == "other";
}

std::vector<std::string> requiredDocumentsForTier(const std::string& tier) {
    if (tier == "individual") {
        return {"national_id", "proof_of_address"};
    }
    if (tier == "sole_proprietor") {
        return {"business_registration", "tax_certificate", "director_id",
                "proof_of_address"};
    }
    // registered_company (and anything unknown falls back to company docs)
    return {"business_registration", "tax_certificate", "director_id",
            "proof_of_address"};
}

TierLimits tierLimitDefaults(const std::string& tier, bool kycApproved) {
    TierLimits limits;
    if (!kycApproved) {
        // Individual caps until KYC is approved (see header comment).
        limits.perTxnMaxMinor = 1000000;    // 10,000.00 GHS
        limits.dailyMinor = 5000000;        // 50,000.00 GHS
        limits.balanceCapMinor = 10000000;  // 100,000.00 GHS
        return limits;
    }
    if (tier == "individual") {
        limits.perTxnMaxMinor = 1000000;
        limits.dailyMinor = 5000000;
        limits.balanceCapMinor = 10000000;
    } else if (tier == "sole_proprietor") {
        limits.perTxnMaxMinor = 10000000;   // 100,000.00 GHS
        limits.dailyMinor = 50000000;       // 500,000.00 GHS
        limits.balanceCapMinor = 100000000;
    } else {
        // registered_company: unlimited by default (explicit
        // merchant_limit rows can still constrain it).
        limits.perTxnMaxMinor = 0;
        limits.dailyMinor = 0;
        limits.balanceCapMinor = 0;
    }
    return limits;
}

bool kycBlocksTransactions(const std::string& kycStatus) {
    return kycStatus == "rejected" || kycStatus == "suspended";
}

}  // namespace magmapay::compliance
