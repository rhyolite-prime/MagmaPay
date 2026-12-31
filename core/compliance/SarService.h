#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::compliance {

// SAR/STR case management + FIU export (FR-16.4). Cases move
// draft -> approved -> filed (with an FIU reference), or draft -> rejected.
// Export produces the FIU JSON payload and records its hash/count; it does
// not by itself change status.

drogon::Task<Json::Value> createSarCase(const auth::IdentityCtx& ctx,
                                        const std::string& alertId,
                                        const std::string& merchantId,
                                        const std::string& subjectName,
                                        const std::string& subjectRef,
                                        const std::string& narrative,
                                        const std::string& ipAddress);

drogon::Task<Json::Value> listSarCases(const auth::IdentityCtx& ctx,
                                       const std::string& status,
                                       const std::string& merchantId);

drogon::Task<Json::Value> getSarCase(const auth::IdentityCtx& ctx,
                                     const std::string& caseId);

// transition: approve|reject|file (file requires fiuReference)
drogon::Task<Json::Value> transitionSarCase(const auth::IdentityCtx& ctx,
                                            const std::string& caseId,
                                            const std::string& transition,
                                            const std::string& fiuReference,
                                            const std::string& ipAddress);

// Builds the FIU export payload for a case, records export evidence
// (count + payload hash), returns the payload JSON.
drogon::Task<Json::Value> exportSarCase(const auth::IdentityCtx& ctx,
                                        const std::string& caseId,
                                        const std::string& ipAddress);

}  // namespace magmapay::compliance
