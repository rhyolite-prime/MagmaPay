#pragma once

#include "../auth/Identity.h"
#include <drogon/orm/DbClient.h>
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>
#include <vector>

namespace magmapay::compliance {

// Sanctions/PEP screening (FR-16.2). Every screening persists a
// compliance_screening_result; hits additionally raise a compliance_alert
// (sanctions = critical/blocked, PEP = high/flagged). Writes use the
// caller's client: pass a transaction-bound client to make the result
// atomic with the screened operation, or the plain client for
// best-effort pre-checks whose evidence must survive a rejected payout.

struct ScreeningOutcome {
    bool matched = false;
    std::string decision;      // clear|flagged|blocked
    std::string kind;          // sanctions|pep (when matched)
    std::string source;
    std::string matchedName;
    int scoreBps = 0;
    std::string entryId;
    std::string resultId;
};

// Screens one candidate name. subjectKind: merchant|beneficiary_name|
// payout_dest. subjectId is the merchant/payout id when known ('' allowed).
drogon::Task<ScreeningOutcome> screenName(
    const drogon::orm::DbClientPtr& db, const std::string& merchantId,
    const std::string& subjectKind, const std::string& subjectRef,
    const std::string& candidateName, const std::string& subjectId);

// Latest screening decision for a merchant's own registration name
// ("clear"|"flagged"|"blocked"|"" when never screened).
drogon::Task<std::string> latestMerchantScreeningDecision(
    const drogon::orm::DbClientPtr& db, const std::string& merchantId);

// --- list administration (platform compliance roles) -----------------------

drogon::Task<Json::Value> listSanctionsEntries(const auth::IdentityCtx& ctx,
                                               bool activeOnly);
drogon::Task<Json::Value> addSanctionsEntry(const auth::IdentityCtx& ctx,
                                            const std::string& source,
                                            const std::string& entryType,
                                            const std::string& name,
                                            const std::string& aliasesCsv,
                                            const std::string& country,
                                            const std::string& ipAddress);
drogon::Task<Json::Value> setSanctionsEntryActive(const auth::IdentityCtx& ctx,
                                                  const std::string& entryId,
                                                  bool active,
                                                  const std::string& ipAddress);

// Manual/auto re-screen by name (platform). Persists like screenName.
drogon::Task<Json::Value> runManualScreening(const auth::IdentityCtx& ctx,
                                             const std::string& merchantId,
                                             const std::string& subjectKind,
                                             const std::string& name,
                                             const std::string& subjectId);

}  // namespace magmapay::compliance
