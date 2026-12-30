#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::compliance {

// Transaction monitoring (FR-16.3): evaluates enabled monitoring_rules
// over trailing windows of succeeded transactions and raises deduped
// compliance_alerts. Runs on the 5-minute tick in main.cc and on demand
// via POST /v1/admin/compliance/evaluate.

struct MonitoringRunSummary {
    int rulesRun = 0;
    int merchantsEvaluated = 0;
    int alertsCreated = 0;
};

drogon::Task<MonitoringRunSummary> runMonitoringEvaluation();

drogon::Task<Json::Value> listMonitoringRules(const auth::IdentityCtx& ctx);

// Partial update: empty/-1 fields leave the stored value unchanged.
drogon::Task<Json::Value> updateMonitoringRule(const auth::IdentityCtx& ctx,
                                               const std::string& code,
                                               bool hasEnabled, bool enabled,
                                               int64_t thresholdCount,
                                               int64_t thresholdMinor,
                                               const std::string& severity,
                                               const std::string& ipAddress);

}  // namespace magmapay::compliance
