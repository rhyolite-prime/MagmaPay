#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace magmapay::compliance {

// Pure transaction-monitoring rule evaluation (FR-16.3). The DB service
// loads succeeded transactions in the rule window and calls these
// evaluators; kept Drogon-free for unit testing.

struct MonitoringRuleDef {
    std::string code;
    std::string metric;  // txn_count|txn_sum|single_amount|structuring
    std::string severity;
    int64_t windowSeconds = 3600;
    int64_t thresholdCount = -1;   // -1 = unset
    int64_t thresholdMinor = -1;   // -1 = unset
    int64_t maxSingleMinor = -1;   // structuring: each txn strictly below this
};

struct TxnPoint {
    int64_t epochSeconds = 0;
    int64_t amountMinor = 0;
    std::string id;
};

struct RuleBreach {
    std::string ruleCode;
    std::string severity;
    std::string summary;
    int64_t observedCount = 0;
    int64_t observedMinor = 0;
    int64_t thresholdCount = 0;
    int64_t thresholdMinor = 0;
};

// Evaluate one rule over the merchant's transactions (any order; the
// evaluator applies the trailing window itself). `nowEpoch` is the
// evaluation instant. Returns at most one breach per rule.
std::vector<RuleBreach> evaluateMonitoringRule(const MonitoringRuleDef& rule,
                                               const std::vector<TxnPoint>& txns,
                                               int64_t nowEpoch);

// Stable per-merchant/per-window dedupe key so repeated evaluation ticks
// do not spam duplicate open alerts (FR-16.3).
std::string monitoringDedupeKey(const std::string& ruleCode,
                                const std::string& merchantId,
                                int64_t nowEpoch, int64_t windowSeconds);

}  // namespace magmapay::compliance
