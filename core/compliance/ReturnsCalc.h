#pragma once

#include <json/json.h>
#include <string>

namespace magmapay::compliance {

// Pure helpers for BoG regulatory returns (FR-16.5): due-date computation
// from cadence + due_rule, and canonical-JSON snapshot checksums. Dates
// are YYYY-MM-DD strings (UTC calendar); the DB service converts the due
// date to a timestamptz (end of day).

// days_from_civil (Howard Hinnant's algorithm): days since 1970-01-01.
int64_t daysFromCivil(int64_t y, unsigned m, unsigned d);
// Inverse of daysFromCivil.
void civilFromDays(int64_t z, int64_t& y, unsigned& m, unsigned& d);

bool parseIsoDate(const std::string& text, int64_t& daysOut);
std::string isoDateFromDays(int64_t days);
int weekdayFromDays(int64_t days);  // 0=Sunday .. 6=Saturday
int daysInMonth(int64_t y, unsigned m);

// Due date for a return covering [periodStart, periodEnd] (inclusive,
// YYYY-MM-DD). dueRule keys (all optional, combined in this order):
//   "days_after_period_end": N  -> periodEnd + N days
//   "day_of_month": N           -> the Nth day of the month *after* the
//                                  period-end month (monthly/quarterly/
//                                  annual returns filed the following month)
//   "weekday": W (0=Sun..6=Sat) -> advance to the next W on/after the above
// With no keys the due date is periodEnd + 1 day.
std::string dueDateFor(const std::string& cadence, const Json::Value& dueRule,
                       const std::string& periodStart,
                       const std::string& periodEnd);

// Canonical JSON: object keys sorted, no insignificant whitespace — the
// stable byte form the snapshot checksum is computed over.
std::string canonicalJson(const Json::Value& value);

// SHA-256 hex of the canonical snapshot (immutable evidence, FR-16.5).
std::string snapshotChecksum(const Json::Value& snapshot);

}  // namespace magmapay::compliance
