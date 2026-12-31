#include "ReportingService.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <sstream>

namespace magmapay::reporting {
namespace {

std::string fieldStr(const drogon::orm::Field& f) {
    return f.isNull() ? std::string{} : f.as<std::string>();
}

// Strict YYYY-MM-DD (same validation as statements).
bool validDate(const std::string& s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i == 4 || i == 7) continue;
        if (s[i] < '0' || s[i] > '9') return false;
    }
    const int year = std::stoi(s.substr(0, 4));
    const int month = std::stoi(s.substr(5, 2));
    const int day = std::stoi(s.substr(8, 2));
    if (month < 1 || month > 12 || day < 1) return false;
    static const int kDays[] = {31, 28, 31, 30, 31, 30,
                                31, 31, 30, 31, 30, 31};
    int maxDay = kDays[month - 1];
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0))
        maxDay = 29;
    return day <= maxDay;
}

ReportWindow checkedWindow(ReportWindow window) {
    if (!validDate(window.from) || !validDate(window.to)) {
        throw ApiError::badRequest("invalid_date_range",
                                   "from/to must be YYYY-MM-DD dates");
    }
    if (window.from > window.to) {
        throw ApiError::badRequest("invalid_date_range",
                                   "from must be on or before to");
    }
    return window;
}

auto requireDb() {
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("reporting_unavailable",
                                    "Reporting service unavailable");
    }
    return db;
}

std::string merchantScope(const auth::IdentityCtx& ctx,
                          const std::string& overrideId) {
    if (ctx.isMerchant()) {
        if (!overrideId.empty() && overrideId != ctx.merchantId) {
            throw ApiError::forbidden(
                "forbidden", "Merchants can only report on their own data");
        }
        return ctx.merchantId;
    }
    return overrideId;
}

std::string csvEscape(const std::string& v) {
    if (v.find_first_of(",\"\n\r") == std::string::npos) return v;
    std::string out = "\"";
    for (char c : v) {
        if (c == '"') out += "\"\"";
        else out += c;
    }
    out += '"';
    return out;
}

void csvHeader(std::ostringstream& os, const char* title,
               const ReportWindow& w) {
    os << "# MagmaPay " << title << "\n";
    os << "# period_from," << w.from << "\n";
    os << "# period_to," << w.to << "\n";
}

}  // namespace

drogon::Task<std::vector<CashFlowRow>> cashFlow(
    const auth::IdentityCtx& ctx, const std::string& merchantIdOverride,
    const std::string& gatewayId, ReportWindow window) {
    window = checkedWindow(window);
    const std::string scope = merchantScope(ctx, merchantIdOverride);
    auto db = requireDb();
    // Phase 9 (§8.1): closed UTC days come from reporting_daily_rollup
    // (refreshed hourly over a trailing window); today is always live so
    // figures are never stale. Equivalence with a pure live scan holds as
    // long as the rollup has been refreshed — the maintenance tick does so
    // hourly and recomputes the last N days to absorb late status flips.
    auto rows = co_await db->execSqlCoro(
        "WITH live AS ("
        " SELECT COALESCE(rail_id,'(internal)') AS rail_id, currency,"
        " count(*) FILTER (WHERE type='inflow' AND status='succeeded')::bigint AS inflow_n,"
        " COALESCE(SUM(amount_minor) FILTER (WHERE type='inflow' AND status='succeeded'),0)::bigint AS inflow_gross,"
        " COALESCE(SUM(fee_minor) FILTER (WHERE type='inflow' AND status='succeeded'),0)::bigint AS inflow_fee,"
        " count(*) FILTER (WHERE type='payout' AND status='succeeded')::bigint AS payout_n,"
        " COALESCE(SUM(amount_minor) FILTER (WHERE type='payout' AND status='succeeded'),0)::bigint AS payout_gross,"
        " COALESCE(SUM(fee_minor) FILTER (WHERE type='payout' AND status='succeeded'),0)::bigint AS payout_fee"
        " FROM \"transaction\""
        " WHERE created_at >= ((now() AT TIME ZONE 'UTC')::date)::timestamp AT TIME ZONE 'UTC'"
        " AND created_at >= $1::date AND created_at < $2::date + interval '1 day'"
        " AND ($3 = '' OR merchant_id = $3::uuid)"
        " AND ($4 = '' OR rail_id = $4)"
        " GROUP BY rail_id, currency),"
        " rolled AS ("
        " SELECT rail_id, currency,"
        " SUM(inflow_n)::bigint AS inflow_n,"
        " SUM(inflow_gross_minor)::bigint AS inflow_gross,"
        " SUM(inflow_fee_minor)::bigint AS inflow_fee,"
        " SUM(payout_n)::bigint AS payout_n,"
        " SUM(payout_gross_minor)::bigint AS payout_gross,"
        " SUM(payout_fee_minor)::bigint AS payout_fee"
        " FROM reporting_daily_rollup"
        " WHERE day >= $1::date"
        " AND day < (now() AT TIME ZONE 'UTC')::date"
        " AND day <= $2::date"
        " AND ($3 = '' OR merchant_id = $3::uuid)"
        " AND ($4 = '' OR rail_id = $4)"
        " GROUP BY rail_id, currency)"
        " SELECT rail_id, currency,"
        " SUM(inflow_n)::bigint AS inflow_n,"
        " SUM(inflow_gross)::bigint AS inflow_gross,"
        " SUM(inflow_fee)::bigint AS inflow_fee,"
        " SUM(payout_n)::bigint AS payout_n,"
        " SUM(payout_gross)::bigint AS payout_gross,"
        " SUM(payout_fee)::bigint AS payout_fee"
        " FROM (SELECT * FROM live UNION ALL SELECT * FROM rolled) combined"
        " GROUP BY rail_id, currency ORDER BY rail_id, currency",
        window.from, window.to, scope, gatewayId);
    std::vector<CashFlowRow> out;
    for (const auto& row : rows) {
        CashFlowRow r;
        r.railId = fieldStr(row["rail_id"]);
        r.currency = fieldStr(row["currency"]);
        r.inflowCount = row["inflow_n"].as<int64_t>();
        r.inflowGrossMinor = row["inflow_gross"].as<int64_t>();
        r.inflowFeeMinor = row["inflow_fee"].as<int64_t>();
        r.payoutCount = row["payout_n"].as<int64_t>();
        r.payoutGrossMinor = row["payout_gross"].as<int64_t>();
        r.payoutFeeMinor = row["payout_fee"].as<int64_t>();
        out.push_back(r);
    }
    co_return out;
}

drogon::Task<std::vector<FeeRow>> feeReport(ReportWindow window,
                                            const std::string& gatewayId) {
    window = checkedWindow(window);
    auto db = requireDb();
    auto rows = co_await db->execSqlCoro(
        "SELECT created_at::date::text AS day,"
        " COALESCE(rail_id,'(internal)') AS rail_id,"
        " COALESCE(SUM(fee_minor) FILTER (WHERE type='inflow'),0)::bigint AS inflow_fee,"
        " COALESCE(SUM(fee_minor) FILTER (WHERE type='payout'),0)::bigint AS payout_fee"
        " FROM \"transaction\""
        " WHERE fee_minor > 0 AND created_at >= $1::date"
        " AND created_at < $2::date + interval '1 day'"
        " AND ($3 = '' OR rail_id = $3)"
        " GROUP BY day, rail_id ORDER BY day, rail_id",
        window.from, window.to, gatewayId);
    std::vector<FeeRow> out;
    for (const auto& row : rows) {
        FeeRow r;
        r.day = fieldStr(row["day"]);
        r.railId = fieldStr(row["rail_id"]);
        r.inflowFeeMinor = row["inflow_fee"].as<int64_t>();
        r.payoutFeeMinor = row["payout_fee"].as<int64_t>();
        r.totalFeeMinor = r.inflowFeeMinor + r.payoutFeeMinor;
        out.push_back(r);
    }
    co_return out;
}

drogon::Task<std::vector<SettlementReportRow>> settlementReport(
    const auth::IdentityCtx& ctx, const std::string& merchantIdOverride,
    ReportWindow window) {
    window = checkedWindow(window);
    const std::string scope = merchantScope(ctx, merchantIdOverride);
    auto db = requireDb();
    // Batches carry no currency of their own; attribute each batch to the
    // currencies of its released items (a batch spanning currencies splits
    // across rows via the item join — batch header totals are NOT multiplied
    // because we sum items, not batch columns).
    auto rows = co_await db->execSqlCoro(
        "SELECT COALESCE(p.gateway_id,'(all rails)') AS gateway_id,"
        " t.currency,"
        " count(DISTINCT b.id)::bigint AS batches,"
        " COALESCE(SUM(i.gross_minor),0)::bigint AS gross,"
        " COALESCE(SUM(i.fee_minor),0)::bigint AS fees,"
        " COALESCE(SUM(i.net_minor),0)::bigint AS net,"
        " count(i.id)::bigint AS txns"
        " FROM settlement_batch b"
        " JOIN settlement_policy p ON p.id = b.policy_id"
        " JOIN settlement_item i ON i.batch_id = b.id AND i.status = 'released'"
        " JOIN \"transaction\" t ON t.id = i.transaction_id"
        " WHERE b.created_at >= $1::date AND b.created_at < $2::date + interval '1 day'"
        " AND ($3 = '' OR b.merchant_id = $3::uuid)"
        " GROUP BY gateway_id, t.currency ORDER BY gateway_id, t.currency",
        window.from, window.to, scope);
    std::vector<SettlementReportRow> out;
    for (const auto& row : rows) {
        SettlementReportRow r;
        r.gatewayId = fieldStr(row["gateway_id"]);
        r.currency = fieldStr(row["currency"]);
        r.batches = row["batches"].as<int64_t>();
        r.grossMinor = row["gross"].as<int64_t>();
        r.feeMinor = row["fees"].as<int64_t>();
        r.netMinor = row["net"].as<int64_t>();
        r.txnCount = row["txns"].as<int64_t>();
        out.push_back(r);
    }
    co_return out;
}

drogon::Task<std::vector<VolumeRow>> volumeReport(ReportWindow window) {
    window = checkedWindow(window);
    auto db = requireDb();
    // Phase 9 hybrid read (see cashFlow): rollups for closed UTC days,
    // live scan for today, merged per merchant.
    auto rows = co_await db->execSqlCoro(
        "WITH live AS ("
        " SELECT t.merchant_id AS merchant_id,"
        " count(*) FILTER (WHERE t.type='inflow' AND t.status='succeeded')::bigint AS inflow_n,"
        " COALESCE(SUM(t.amount_minor) FILTER (WHERE t.type='inflow' AND t.status='succeeded'),0)::bigint AS inflow_gross,"
        " count(*) FILTER (WHERE t.type='payout' AND t.status='succeeded')::bigint AS payout_n,"
        " COALESCE(SUM(t.amount_minor) FILTER (WHERE t.type='payout' AND t.status='succeeded'),0)::bigint AS payout_gross"
        " FROM \"transaction\" t"
        " WHERE t.created_at >= ((now() AT TIME ZONE 'UTC')::date)::timestamp AT TIME ZONE 'UTC'"
        " AND t.created_at >= $1::date AND t.created_at < $2::date + interval '1 day'"
        " GROUP BY t.merchant_id),"
        " rolled AS ("
        " SELECT merchant_id,"
        " SUM(inflow_n)::bigint AS inflow_n,"
        " SUM(inflow_gross_minor)::bigint AS inflow_gross,"
        " SUM(payout_n)::bigint AS payout_n,"
        " SUM(payout_gross_minor)::bigint AS payout_gross"
        " FROM reporting_daily_rollup"
        " WHERE day >= $1::date AND day < (now() AT TIME ZONE 'UTC')::date"
        " AND day <= $2::date"
        " GROUP BY merchant_id),"
        " merged AS ("
        " SELECT merchant_id, SUM(inflow_n)::bigint AS inflow_n,"
        " SUM(inflow_gross)::bigint AS inflow_gross,"
        " SUM(payout_n)::bigint AS payout_n,"
        " SUM(payout_gross)::bigint AS payout_gross"
        " FROM (SELECT * FROM live UNION ALL SELECT * FROM rolled) combined"
        " GROUP BY merchant_id)"
        " SELECT x.merchant_id::text AS merchant_id, m.merchant_code,"
        " x.inflow_n, x.inflow_gross, x.payout_n, x.payout_gross"
        " FROM merged x JOIN merchant m ON m.id = x.merchant_id"
                " ORDER BY x.inflow_gross DESC LIMIT 500",
        window.from, window.to);
    std::vector<VolumeRow> out;
    for (const auto& row : rows) {
        VolumeRow r;
        r.merchantId = fieldStr(row["merchant_id"]);
        r.merchantCode = fieldStr(row["merchant_code"]);
        r.inflowCount = row["inflow_n"].as<int64_t>();
        r.inflowGrossMinor = row["inflow_gross"].as<int64_t>();
        r.payoutCount = row["payout_n"].as<int64_t>();
        r.payoutGrossMinor = row["payout_gross"].as<int64_t>();
        out.push_back(r);
    }
    co_return out;
}

std::string cashFlowToCsv(const std::vector<CashFlowRow>& rows,
                          const ReportWindow& w) {
    std::ostringstream os;
    csvHeader(os, "cash flow report", w);
    os << "rail_id,currency,inflow_count,inflow_gross_minor,inflow_fee_minor,"
          "payout_count,payout_gross_minor,payout_fee_minor\n";
    for (const auto& r : rows) {
        os << csvEscape(r.railId) << ',' << csvEscape(r.currency) << ','
           << r.inflowCount << ',' << r.inflowGrossMinor << ','
           << r.inflowFeeMinor << ',' << r.payoutCount << ','
           << r.payoutGrossMinor << ',' << r.payoutFeeMinor << '\n';
    }
    return os.str();
}

std::string feeReportToCsv(const std::vector<FeeRow>& rows,
                           const ReportWindow& w) {
    std::ostringstream os;
    csvHeader(os, "fee and commission report", w);
    os << "day,rail_id,inflow_fee_minor,payout_fee_minor,total_fee_minor\n";
    for (const auto& r : rows) {
        os << csvEscape(r.day) << ',' << csvEscape(r.railId) << ','
           << r.inflowFeeMinor << ',' << r.payoutFeeMinor << ','
           << r.totalFeeMinor << '\n';
    }
    return os.str();
}

std::string settlementReportToCsv(const std::vector<SettlementReportRow>& rows,
                                  const ReportWindow& w) {
    std::ostringstream os;
    csvHeader(os, "settlement report", w);
    os << "gateway_id,currency,batches,gross_minor,fee_minor,net_minor,txn_count\n";
    for (const auto& r : rows) {
        os << csvEscape(r.gatewayId) << ',' << csvEscape(r.currency) << ','
           << r.batches << ',' << r.grossMinor << ',' << r.feeMinor << ','
           << r.netMinor << ',' << r.txnCount << '\n';
    }
    return os.str();
}

std::string volumeReportToCsv(const std::vector<VolumeRow>& rows,
                              const ReportWindow& w) {
    std::ostringstream os;
    csvHeader(os, "merchant volume report", w);
    os << "merchant_id,merchant_code,inflow_count,inflow_gross_minor,"
          "payout_count,payout_gross_minor\n";
    for (const auto& r : rows) {
        os << csvEscape(r.merchantId) << ',' << csvEscape(r.merchantCode)
           << ',' << r.inflowCount << ',' << r.inflowGrossMinor << ','
           << r.payoutCount << ',' << r.payoutGrossMinor << '\n';
    }
    return os.str();
}

}  // namespace magmapay::reporting
