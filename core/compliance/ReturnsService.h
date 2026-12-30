#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::compliance {

// BoG regulatory returns (FR-16.5). Definitions are versioned
// configuration (code + version + cadence/due rule + field mappings) —
// never hardcoded templates. Generation snapshots period metrics with a
// SHA-256 checksum; preparer/checker approval (maker != checker) gates
// submission; acknowledgement (or rejection) from the recipient is
// recorded. Snapshots are immutable once prepared.

drogon::Task<Json::Value> listReturnDefinitions(const auth::IdentityCtx& ctx);

drogon::Task<Json::Value> createReturnDefinition(
    const auth::IdentityCtx& ctx, const std::string& code, int64_t version,
    const std::string& name, const std::string& recipient,
    const std::string& format, const std::string& cadence,
    const Json::Value& dueRule, const Json::Value& fieldMappings,
    const std::string& ipAddress);

// Generates (prepares) a return for [periodStart, periodEnd] inclusive
// (YYYY-MM-DD). 409 when a return already exists for the period.
drogon::Task<Json::Value> generateReturn(const auth::IdentityCtx& ctx,
                                         const std::string& definitionId,
                                         const std::string& periodStart,
                                         const std::string& periodEnd,
                                         const std::string& ipAddress);

drogon::Task<Json::Value> listReturns(const auth::IdentityCtx& ctx,
                                      const std::string& status,
                                      bool overdueOnly);

drogon::Task<Json::Value> getReturn(const auth::IdentityCtx& ctx,
                                    const std::string& returnId);

// action: check (maker != preparer) | submit | acknowledge | reject
// acknowledgement requires a non-empty reference.
drogon::Task<Json::Value> transitionReturn(const auth::IdentityCtx& ctx,
                                           const std::string& returnId,
                                           const std::string& action,
                                           const std::string& reference,
                                           const std::string& note,
                                           const std::string& ipAddress);

// Snapshot payload in the definition's format (json object, or csv text
// wrapped as {format, csv}).
drogon::Task<Json::Value> exportReturn(const auth::IdentityCtx& ctx,
                                       const std::string& returnId);

}  // namespace magmapay::compliance
