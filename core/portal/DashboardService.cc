#include "DashboardService.h"
#include "../http/ServiceError.h"
#include "../ledger/LedgerService.h"
#include <drogon/drogon.h>

namespace magmapay::portal {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

std::string effectiveMerchantId(const auth::IdentityCtx& ctx,
                                const std::string& overrideId) {
    if (ctx.isMerchant()) {
        if (!overrideId.empty() && overrideId != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden", "Merchants can only access their own data");
        }
        return ctx.merchantId;
    }
    if (overrideId.empty()) {
        throw ApiError::badRequest(
            "merchant_id_required", "merchant_id query parameter is required");
    }
    return overrideId;
}

}  // namespace

drogon::Task<Json::Value> dashboardSummary(const auth::IdentityCtx& ctx,
                                           const std::string& merchantIdOverride) {
    const std::string merchantId = effectiveMerchantId(ctx, merchantIdOverride);
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
    // Balances via the ledger read (same shape as GET /v1/balance).
    Json::Value wallets =
        co_await ledger::walletBalances(ctx, merchantIdOverride);

    // 7-day inflow/outflow series ending today (Africa/Accra is UTC, so
    // date_trunc on now() is the local business day — same convention as
    // the payout limit checks).
    //   inflow  = succeeded collections created that day (principal only)
    //   outflow = payouts created that day in pending/processing/succeeded
    //             (amount + fee, funds committed) + succeeded transfers out
    //             (principal; the fee is a ledger entry, not in amount)
    auto series = co_await db->execSqlCoro(
        "SELECT d::date::text AS day,"
        " COALESCE(SUM(t.amount_minor) FILTER (WHERE t.type = 'inflow'"
        "   AND t.status = 'succeeded'), 0)::bigint AS inflow_minor,"
        " COALESCE(SUM(t.amount_minor + t.fee_minor) FILTER (WHERE"
        "   t.type = 'payout' AND t.status IN ('pending','processing','succeeded')), 0)::bigint"
        "   + COALESCE(SUM(t.amount_minor) FILTER (WHERE t.type = 'transfer'"
        "   AND t.status = 'succeeded'), 0)::bigint AS outflow_minor"
        " FROM generate_series(date_trunc('day', now()) - interval '6 days',"
        "                      date_trunc('day', now()), interval '1 day') AS d"
        " LEFT JOIN \"transaction\" t ON t.merchant_id = $1::uuid"
        "   AND t.created_at >= d AND t.created_at < d + interval '1 day'"
        " GROUP BY d ORDER BY d",
        merchantId);
    Json::Value daily(Json::arrayValue);
    int64_t todayInflow = 0;
    int64_t todayOutflow = 0;
    for (const auto& row : series) {
        Json::Value day;
        day["date"] = fieldStr(row["day"]);
        day["inflowMinor"] = row["inflow_minor"].as<int64_t>();
        day["outflowMinor"] = row["outflow_minor"].as<int64_t>();
        daily.append(day);
        todayInflow = day["inflowMinor"].asInt64();
        todayOutflow = day["outflowMinor"].asInt64();
    }

    auto pending = co_await db->execSqlCoro(
        "SELECT count(*)::bigint AS n FROM \"transaction\""
        " WHERE merchant_id = $1::uuid AND type = 'payout'"
        " AND status IN ('pending','processing')",
        merchantId);
    const int64_t pendingPayouts =
        pending.empty() ? 0 : pending[0]["n"].as<int64_t>();

    // Recent activity reuses the ledger list read (same item shape).
    Json::Value recent =
        co_await ledger::listTransactions(ctx, merchantIdOverride, "", "", 10, "", "");

    Json::Value out;
    out["merchantId"] = merchantId;
    out["wallets"] = wallets;
    out["todayInflowMinor"] = todayInflow;
    out["todayOutflowMinor"] = todayOutflow;
    out["pendingPayouts"] = pendingPayouts;
    out["dailySeries"] = daily;
    out["recentTransactions"] =
        recent.isObject() && recent.isMember("items") ? recent["items"]
                                                      : Json::Value(Json::arrayValue);
    co_return out;
}

}  // namespace magmapay::portal
