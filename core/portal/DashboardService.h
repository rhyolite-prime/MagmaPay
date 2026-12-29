#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::portal {

// Merchant dashboard aggregate (Phase 5, FR-9.1): wallet balances, today's
// inflow/outflow, recent transactions, pending payout count and a 7-day
// inflow/outflow series for charts. Tenant scope resolves exactly like the
// ledger reads: merchants see only their own data; platform operators pass
// merchant_id explicitly.
drogon::Task<Json::Value> dashboardSummary(const auth::IdentityCtx& ctx,
                                           const std::string& merchantIdOverride);

}  // namespace magmapay::portal
