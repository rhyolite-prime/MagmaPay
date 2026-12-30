#pragma once

#include <drogon/orm/DbClient.h>
#include <drogon/utils/coroutine.h>
#include <cstdint>
#include <string>

namespace magmapay::compliance {

// platform_config table access (Phase 8): operational thresholds that
// operators can tune without redeploys (step-up payout threshold, audit
// retention window). Missing/invalid values fall back to the caller's
// default — money movement must never break on a config typo.

drogon::Task<int64_t> configInt64(const drogon::orm::DbClientPtr& db,
                                  const std::string& key, int64_t fallback);

drogon::Task<std::string> configText(const drogon::orm::DbClientPtr& db,
                                     const std::string& key,
                                     const std::string& fallback);

drogon::Task<void> setConfig(const drogon::orm::DbClientPtr& db,
                             const std::string& key, const std::string& value,
                             const std::string& updatedBySubjectId);

}  // namespace magmapay::compliance
