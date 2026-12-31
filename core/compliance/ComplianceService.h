#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <cstdint>
#include <string>

namespace magmapay::compliance {

// Compliance alerts (FR-16.3/16.4), platform ops summary (§13
// observability), data-subject erasure (FR-16.6) and the audit retention
// job (FR-16.7). Step-up TOTP for erasure is enforced by the controller.

drogon::Task<Json::Value> listAlerts(const auth::IdentityCtx& ctx,
                                     const std::string& merchantId,
                                     const std::string& status,
                                     const std::string& severity,
                                     int limit);

drogon::Task<Json::Value> updateAlert(const auth::IdentityCtx& ctx,
                                      const std::string& alertId,
                                      const std::string& status,
                                      const std::string& assignedTo,
                                      const std::string& note,
                                      const std::string& ipAddress);

// Platform operations dashboard payload (FR-15.3, §13): throughput,
// queues, breaks, alerts, float and SLO flags.
drogon::Task<Json::Value> opsSummary(const auth::IdentityCtx& ctx);

// Data-subject erasure (FR-16.6): scrubs the subject's PII from the audit
// trail, disables the user, deletes TOTP credentials/challenges and bumps
// the session version — all in one transaction, audited with a hash only.
drogon::Task<Json::Value> eraseSubject(const auth::IdentityCtx& ctx,
                                       const std::string& merchantId,
                                       const std::string& email,
                                       const std::string& reason,
                                       const std::string& ipAddress);

// Runs one audit-retention scrub pass (platform_config window).
drogon::Task<Json::Value> runRetentionJob(const auth::IdentityCtx& ctx,
                                          const std::string& ipAddress);

}  // namespace magmapay::compliance
