#include "MonitoringRules.h"
#include <algorithm>

namespace magmapay::compliance {

std::vector<RuleBreach> evaluateMonitoringRule(const MonitoringRuleDef& rule,
                                               const std::vector<TxnPoint>& txns,
                                               int64_t nowEpoch) {
    const int64_t from = nowEpoch - rule.windowSeconds;
    std::vector<TxnPoint> inWindow;
    inWindow.reserve(txns.size());
    for (const auto& t : txns) {
        if (t.epochSeconds > from && t.epochSeconds <= nowEpoch) {
            inWindow.push_back(t);
        }
    }

    RuleBreach breach;
    breach.ruleCode = rule.code;
    breach.severity = rule.severity;

    if (rule.metric == "txn_count") {
        if (rule.thresholdCount < 0) return {};
        breach.thresholdCount = rule.thresholdCount;
        breach.observedCount = static_cast<int64_t>(inWindow.size());
        if (breach.observedCount <= rule.thresholdCount) return {};
        breach.summary = "Velocity: " + std::to_string(breach.observedCount) +
                         " transactions in " +
                         std::to_string(rule.windowSeconds / 60) +
                         " minutes (threshold " +
                         std::to_string(rule.thresholdCount) + ")";
        return {breach};
    }

    if (rule.metric == "txn_sum") {
        if (rule.thresholdMinor < 0) return {};
        int64_t sum = 0;
        for (const auto& t : inWindow) sum += t.amountMinor;
        breach.thresholdMinor = rule.thresholdMinor;
        breach.observedMinor = sum;
        breach.observedCount = static_cast<int64_t>(inWindow.size());
        if (sum <= rule.thresholdMinor) return {};
        breach.summary = "Velocity: " + std::to_string(sum) +
                         " minor units in " +
                         std::to_string(rule.windowSeconds / 60) +
                         " minutes (threshold " +
                         std::to_string(rule.thresholdMinor) + ")";
        return {breach};
    }

    if (rule.metric == "single_amount") {
        if (rule.thresholdMinor < 0) return {};
        int64_t largest = 0;
        int64_t offenders = 0;
        for (const auto& t : inWindow) {
            if (t.amountMinor >= rule.thresholdMinor) {
                ++offenders;
                largest = std::max(largest, t.amountMinor);
            }
        }
        breach.thresholdMinor = rule.thresholdMinor;
        breach.observedMinor = largest;
        breach.observedCount = offenders;
        if (offenders == 0) return {};
        breach.summary = "Large transaction: " + std::to_string(largest) +
                         " minor units (threshold " +
                         std::to_string(rule.thresholdMinor) + ", " +
                         std::to_string(offenders) + " in window)";
        return {breach};
    }

    if (rule.metric == "structuring") {
        if (rule.thresholdCount < 0 || rule.thresholdMinor < 0 ||
            rule.maxSingleMinor < 0) {
            return {};
        }
        int64_t count = 0;
        int64_t sum = 0;
        for (const auto& t : inWindow) {
            if (t.amountMinor < rule.maxSingleMinor) {
                ++count;
                sum += t.amountMinor;
            }
        }
        breach.thresholdCount = rule.thresholdCount;
        breach.thresholdMinor = rule.thresholdMinor;
        breach.observedCount = count;
        breach.observedMinor = sum;
        if (count < rule.thresholdCount || sum < rule.thresholdMinor) {
            return {};
        }
        breach.summary =
            "Possible structuring: " + std::to_string(count) +
            " transactions just below " +
            std::to_string(rule.maxSingleMinor) +
            " minor units in " + std::to_string(rule.windowSeconds / 60) +
            " minutes, totalling " + std::to_string(sum);
        return {breach};
    }

    return {};
}

std::string monitoringDedupeKey(const std::string& ruleCode,
                                const std::string& merchantId,
                                int64_t nowEpoch, int64_t windowSeconds) {
    const int64_t window =
        windowSeconds > 0 ? windowSeconds : 3600;
    const int64_t bucket = nowEpoch / window;
    return "monitoring:" + ruleCode + ":" + merchantId + ":" +
           std::to_string(bucket);
}

}  // namespace magmapay::compliance
