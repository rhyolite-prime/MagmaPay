#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::portal {

// Account statement (Phase 5, FR-9.6): customer-wallet ledger lines for one
// merchant wallet over an inclusive date period (Africa/Accra = UTC days),
// with opening/closing balances derived from balance_after_minor anchors.
// Empty from/to default to the trailing 30 days ending today.
struct StatementRequest {
    std::string merchantIdOverride;
    std::string currency;  // empty = GHS-preferred first wallet
    std::string from;      // YYYY-MM-DD inclusive
    std::string to;        // YYYY-MM-DD inclusive
};

drogon::Task<Json::Value> buildStatement(const auth::IdentityCtx& ctx,
                                         StatementRequest req);

// Renders a buildStatement() result as CSV (summary comment lines, then
// the line items). Pure function — unit-tested.
std::string statementToCsv(const Json::Value& statement);

}  // namespace magmapay::portal
