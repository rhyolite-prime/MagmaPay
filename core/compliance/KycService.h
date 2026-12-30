#pragma once

#include "../auth/Identity.h"
#include <drogon/orm/DbClient.h>
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::compliance {

// KYC lifecycle (FR-2.2–2.5, FR-16.1): documents, submission/review
// workflow, data-protection consent (FR-16.6) and the transaction gate
// enforced on money movement.

// Throws 403 kyc_not_approved when the merchant's KYC is rejected or
// suspended; 404 when the merchant does not exist. Draft/submitted/
// under-review pass (tier-capped limits apply at enforcement points).
drogon::Task<void> requireKycGate(const drogon::orm::DbClientPtr& db,
                                  const std::string& merchantId);

// Adds a KYC document (status pending). Merchant users: own merchant only.
// Document bytes live in an external doc store; only the ref is recorded.
drogon::Task<Json::Value> addKycDocument(const auth::IdentityCtx& ctx,
                                         const std::string& merchantId,
                                         const std::string& docType,
                                         const std::string& documentRef,
                                         const std::string& ipAddress);

drogon::Task<Json::Value> listKycDocuments(const auth::IdentityCtx& ctx,
                                           const std::string& merchantId);

// Platform compliance review of one document: decision approved|rejected.
drogon::Task<Json::Value> reviewKycDocument(const auth::IdentityCtx& ctx,
                                            const std::string& documentId,
                                            const std::string& decision,
                                            const std::string& note,
                                            const std::string& ipAddress);

// Moves KYC draft|rejected|suspended -> submitted. Requires every
// tier-required document type to be present (400 kyc_documents_missing
// otherwise, with the missing types listed in the message).
drogon::Task<Json::Value> submitKyc(const auth::IdentityCtx& ctx,
                                    const std::string& merchantId,
                                    const std::string& ipAddress);

// Platform review: decision under_review|approved|rejected. Approval
// requires all required documents approved and no blocked sanctions
// screening for the merchant (409s otherwise). Optional riskLevel
// (low|medium|high) adjusts the merchant risk tier on approval.
drogon::Task<Json::Value> reviewKyc(const auth::IdentityCtx& ctx,
                                    const std::string& merchantId,
                                    const std::string& decision,
                                    const std::string& riskLevel,
                                    const std::string& ipAddress);

// Captures data-protection consent (FR-16.6) into merchant.settings.
drogon::Task<Json::Value> recordMerchantConsent(const auth::IdentityCtx& ctx,
                                                const std::string& merchantId,
                                                const std::string& version,
                                                const std::string& ipAddress);

// {merchantId, tier, kycStatus, riskLevel, requiredDocuments[], documents[], consent}
drogon::Task<Json::Value> getKycSummary(const auth::IdentityCtx& ctx,
                                        const std::string& merchantId);

}  // namespace magmapay::compliance
