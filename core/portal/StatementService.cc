#include "StatementService.h"
#include "../http/ServiceError.h"
#include <drogon/drogon.h>
#include <ctime>
#include <sstream>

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

// Strict YYYY-MM-DD with real calendar validation (days-in-month incl.
// leap years). Returns false on any malformation.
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

std::string formatUtcDate(std::time_t t) {
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
    return buf;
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

}  // namespace

drogon::Task<Json::Value> buildStatement(const auth::IdentityCtx& ctx,
                                         StatementRequest req) {
    const std::string merchantId =
        effectiveMerchantId(ctx, req.merchantIdOverride);
    if (req.from.empty() || req.to.empty()) {
        const std::time_t now = std::time(nullptr);
        if (req.to.empty()) req.to = formatUtcDate(now);
        if (req.from.empty())
            req.from = formatUtcDate(now - 29 * 86400);
    }
    if (!validDate(req.from) || !validDate(req.to)) {
        throw ApiError::badRequest(
            "invalid_date_range", "from/to must be YYYY-MM-DD dates");
    }
    if (req.from > req.to) {
        throw ApiError::badRequest(
            "invalid_date_range", "from must be on or before to");
    }
    auto db = drogon::app().getDbClient();
    if (!db) {
        throw ApiError::unavailable("ledger_unavailable",
                                    "Ledger service unavailable");
    }
    // Range cap: reject spans over 366 days (SQL-side check via julianday
    // on date subtraction — integer days between the two dates).
    auto span = co_await db->execSqlCoro(
        "SELECT ($2::date - $1::date) AS days", req.from, req.to);
    if (!span.empty() && span[0]["days"].as<int64_t>() > 366) {
        throw ApiError::badRequest(
            "invalid_date_range", "Statement period may not exceed 366 days");
    }

    // Resolve the wallet: exact currency when given, else the merchant's
    // GHS wallet if present, else their first wallet by currency.
    std::string walletId;
    std::string currency = req.currency;
    if (!currency.empty()) {
        auto walletRows = co_await db->execSqlCoro(
            "SELECT id::text AS id FROM wallet"
            " WHERE merchant_id = $1::uuid AND currency = $2",
            merchantId, currency);
        if (!walletRows.empty()) walletId = fieldStr(walletRows[0]["id"]);
    } else {
        auto walletRows = co_await db->execSqlCoro(
            "SELECT id::text AS id, currency FROM wallet"
            " WHERE merchant_id = $1::uuid"
            " ORDER BY (currency = 'GHS') DESC, currency LIMIT 1",
            merchantId);
        if (!walletRows.empty()) {
            walletId = fieldStr(walletRows[0]["id"]);
            currency = fieldStr(walletRows[0]["currency"]);
        }
    }
    if (walletId.empty()) {
        throw ApiError::notFound("wallet_not_found",
                                 "No wallet for this merchant/currency");
    }

    // Opening anchor: balance_after of the last customer-wallet entry
    // strictly before the period (0 when the ledger starts inside it).
    auto opening = co_await db->execSqlCoro(
        "SELECT balance_after_minor FROM ledger_entry"
        " WHERE wallet_id = $1::uuid AND account_code = 'customer_wallet'"
        " AND created_at < $2::date"
        " ORDER BY created_at DESC, id DESC LIMIT 1",
        walletId, req.from);
    const int64_t openingBalance =
        opening.empty() ? 0 : opening[0]["balance_after_minor"].as<int64_t>();

    auto rows = co_await db->execSqlCoro(
        "SELECT created_at::text AS created_at, reference, direction,"
        " amount_minor, balance_after_minor,"
        " transaction_id::text AS transaction_id, idempotency_key"
        " FROM ledger_entry"
        " WHERE wallet_id = $1::uuid AND account_code = 'customer_wallet'"
        " AND created_at >= $2::date"
        " AND created_at < $3::date + interval '1 day'"
        " ORDER BY created_at ASC, id ASC LIMIT 10000",
        walletId, req.from, req.to);

    Json::Value lines(Json::arrayValue);
    int64_t totalIn = 0;
    int64_t totalOut = 0;
    int64_t closingBalance = openingBalance;
    for (const auto& row : rows) {
        Json::Value line;
        const std::string direction = fieldStr(row["direction"]);
        const int64_t amount = row["amount_minor"].as<int64_t>();
        line["createdAt"] = fieldStr(row["created_at"]);
        line["reference"] = fieldStr(row["reference"]);
        line["direction"] = direction;
        line["amountMinor"] = amount;
        line["balanceAfterMinor"] =
            row["balance_after_minor"].isNull()
                ? Json::nullValue
                : Json::Value(row["balance_after_minor"].as<int64_t>());
        line["transactionId"] = row["transaction_id"].isNull()
                                    ? Json::nullValue
                                    : Json::Value(fieldStr(row["transaction_id"]));
        line["idempotencyKey"] = fieldStr(row["idempotency_key"]);
        if (direction == "credit") totalIn += amount;
        else if (direction == "debit") totalOut += amount;
        if (!row["balance_after_minor"].isNull())
            closingBalance = row["balance_after_minor"].as<int64_t>();
        lines.append(line);
    }

    Json::Value out;
    out["merchantId"] = merchantId;
    out["walletId"] = walletId;
    out["currency"] = currency;
    Json::Value period;
    period["from"] = req.from;
    period["to"] = req.to;
    out["period"] = period;
    out["openingBalanceMinor"] = openingBalance;
    out["closingBalanceMinor"] = closingBalance;
    out["totalInMinor"] = totalIn;
    out["totalOutMinor"] = totalOut;
    out["lineCount"] = static_cast<int64_t>(lines.size());
    out["truncated"] = lines.size() >= 10000;
    out["lines"] = lines;
    co_return out;
}

std::string statementToCsv(const Json::Value& st) {
    std::ostringstream os;
    os << "# MagmaPay statement\n";
    os << "# merchant_id," << st.get("merchantId", "").asString() << "\n";
    os << "# wallet_id," << st.get("walletId", "").asString() << "\n";
    os << "# currency," << st.get("currency", "").asString() << "\n";
    const Json::Value period = st.get("period", Json::Value(Json::objectValue));
    os << "# period_from," << period.get("from", "").asString() << "\n";
    os << "# period_to," << period.get("to", "").asString() << "\n";
    os << "# opening_balance_minor,"
       << st.get("openingBalanceMinor", 0).asInt64() << "\n";
    os << "# closing_balance_minor,"
       << st.get("closingBalanceMinor", 0).asInt64() << "\n";
    os << "# total_in_minor," << st.get("totalInMinor", 0).asInt64() << "\n";
    os << "# total_out_minor," << st.get("totalOutMinor", 0).asInt64() << "\n";
    os << "created_at,reference,direction,amount_minor,balance_after_minor,"
           "transaction_id,idempotency_key\n";
    const Json::Value lines = st.get("lines", Json::Value(Json::arrayValue));
    for (const auto& line : lines) {
        os << csvEscape(line.get("createdAt", "").asString()) << ','
           << csvEscape(line.get("reference", "").asString()) << ','
           << csvEscape(line.get("direction", "").asString()) << ','
           << line.get("amountMinor", 0).asInt64() << ',';
        const Json::Value bal = line.get("balanceAfterMinor", Json::nullValue);
        if (!bal.isNull()) os << bal.asInt64();
        os << ','
           << csvEscape(line.get("transactionId", "").asString()) << ','
           << csvEscape(line.get("idempotencyKey", "").asString()) << '\n';
    }
    return os.str();
}

}  // namespace magmapay::portal
