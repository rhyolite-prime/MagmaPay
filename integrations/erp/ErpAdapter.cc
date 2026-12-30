#include "ErpAdapter.h"
#include <algorithm>
#include <set>
#include <sstream>

namespace magmapay::erp {
namespace {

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

std::string jsonScalar(const Json::Value& v) {
    if (v.isNull()) return {};
    if (v.isIntegral() || v.isNumeric()) {
        return std::to_string(v.asInt64());
    }
    if (v.isBool()) return v.asBool() ? "true" : "false";
    if (v.isString()) return v.asString();
    Json::StreamWriterBuilder builder;
    builder["indentation"] = "";
    return Json::writeString(builder, v);
}

void applyFieldMapping(Json::Value& record, const Json::Value& fieldMapping) {
    if (!fieldMapping.isObject()) return;
    for (auto it = fieldMapping.begin(); it != fieldMapping.end(); ++it) {
        if (!it->isString()) continue;
        const std::string from = it.name();
        const std::string to = it->asString();
        if (from.empty() || to.empty() || from == to) continue;
        if (!record.isMember(from)) continue;
        record[to] = record[from];
        record.removeMember(from);
    }
}

std::string descriptionOf(const ErpTxn& txn) {
    std::string desc = txn.type;
    if (!txn.customerRef.empty()) desc += " · " + txn.customerRef;
    if (!txn.railId.empty()) desc += " · " + txn.railId;
    return desc;
}

}  // namespace

bool validErpProvider(const std::string& provider) {
    return provider == "generic" || provider == "odoo" ||
           provider == "quickbooks" || provider == "sage";
}

std::string erpReferenceOf(const ErpTxn& txn) {
    return txn.externalRef.empty() ? txn.id : txn.externalRef;
}

int64_t erpNetMinor(const ErpTxn& txn) {
    return txn.type == "payout" ? txn.amountMinor + txn.feeMinor
                                : txn.amountMinor - txn.feeMinor;
}

std::string minorToMajorString(int64_t minor) {
    const bool negative = minor < 0;
    const int64_t absValue = negative ? -minor : minor;
    const int64_t major = absValue / 100;
    const int64_t cents = absValue % 100;
    std::string out = std::to_string(major) + ".";
    if (cents < 10) out += "0";
    out += std::to_string(cents);
    return negative ? "-" + out : out;
}

std::string journalNameFor(const std::string& provider) {
    if (provider == "odoo") return "MISC";
    if (provider == "quickbooks") return "JournalEntry";
    if (provider == "sage") return "GL";
    return "GL";
}

Json::Value mapTransaction(const ErpTxn& txn, const std::string& provider,
                           const Json::Value& fieldMapping) {
    Json::Value rec(Json::objectValue);
    const std::string reference = erpReferenceOf(txn);
    const std::string description = descriptionOf(txn);
    const int64_t net = erpNetMinor(txn);

    if (provider == "odoo") {
        rec["ref"] = reference;
        rec["date"] = txn.date;
        rec["journal"] = journalNameFor(provider);
        rec["move_type"] = "entry";
        rec["partner_ref"] = txn.customerRef;
        rec["currency"] = txn.currency;
        rec["type"] = txn.type;
        rec["amount_minor"] = txn.amountMinor;
        rec["fee_minor"] = txn.feeMinor;
        rec["net_minor"] = net;
        Json::Value lines(Json::arrayValue);
        if (txn.type == "inflow") {
            Json::Value bank;
            bank["account_code"] = "101000";
            bank["account_name"] = "Bank — Operating";
            bank["debit_minor"] = net;
            bank["credit_minor"] = 0;
            lines.append(bank);
            Json::Value revenue;
            revenue["account_code"] = "400000";
            revenue["account_name"] = "Customer receipts";
            revenue["debit_minor"] = 0;
            revenue["credit_minor"] = txn.amountMinor;
            lines.append(revenue);
        } else {
            Json::Value payout;
            payout["account_code"] = "500000";
            payout["account_name"] = "Payouts";
            payout["debit_minor"] = txn.amountMinor;
            payout["credit_minor"] = 0;
            lines.append(payout);
            Json::Value bank;
            bank["account_code"] = "101000";
            bank["account_name"] = "Bank — Operating";
            bank["debit_minor"] = 0;
            bank["credit_minor"] = txn.amountMinor + txn.feeMinor;
            lines.append(bank);
        }
        rec["line_ids"] = lines;
        rec["description"] = description;
    } else if (provider == "quickbooks") {
        std::string txnType = "JournalEntry";
        if (txn.type == "inflow") txnType = "SalesReceipt";
        else if (txn.type == "payout") txnType = "BillPayment";
        else if (txn.type == "transfer") txnType = "Transfer";
        rec["TxnType"] = txnType;
        rec["DocNumber"] = reference;
        rec["TxnDate"] = txn.date;
        rec["TotalAmt"] = minorToMajorString(txn.amountMinor);
        rec["CurrencyCode"] = txn.currency;
        rec["CustomerRef"] = txn.customerRef;
        rec["PrivateNote"] = description;
        rec["AmountMinor"] = txn.amountMinor;
        rec["FeeMinor"] = txn.feeMinor;
        rec["NetMinor"] = net;
        rec["RailId"] = txn.railId;
    } else if (provider == "sage") {
        rec["transaction_type"] = txn.type == "inflow" ? "sales_receipt"
                                    : (txn.type == "payout" ? "payment"
                                                            : txn.type);
        rec["reference"] = reference;
        rec["date"] = txn.date;
        rec["nominal_code"] = txn.type == "inflow" ? "400000" : "500000";
        rec["bank_nominal_code"] = "101000";
        rec["amount_minor"] = txn.amountMinor;
        rec["fee_minor"] = txn.feeMinor;
        rec["net_minor"] = net;
        rec["currency"] = txn.currency;
        rec["customer_ref"] = txn.customerRef;
        rec["description"] = description;
    } else {  // generic
        rec["id"] = txn.id;
        rec["date"] = txn.date;
        rec["type"] = txn.type;
        rec["status"] = txn.status;
        rec["reference"] = reference;
        rec["amount_minor"] = txn.amountMinor;
        rec["fee_minor"] = txn.feeMinor;
        rec["net_minor"] = net;
        rec["currency"] = txn.currency;
        rec["external_ref"] = txn.externalRef;
        rec["customer_ref"] = txn.customerRef;
        rec["rail_id"] = txn.railId;
        rec["merchant_id"] = txn.merchantId;
        rec["description"] = description;
    }
    applyFieldMapping(rec, fieldMapping);
    return rec;
}

std::vector<Json::Value> glLinesFor(const ErpTxn& txn,
                                    const std::string& provider) {
    std::vector<Json::Value> lines;
    if (txn.type != "inflow" && txn.type != "payout") return lines;
    const std::string reference = erpReferenceOf(txn);
    const std::string journal = journalNameFor(provider);
    const auto makeLine = [&](const char* accountCode,
                              const char* accountName, int64_t debit,
                              int64_t credit) {
        Json::Value line;
        line["date"] = txn.date;
        line["journal"] = journal;
        line["account_code"] = accountCode;
        line["account_name"] = accountName;
        line["debit_minor"] = debit;
        line["credit_minor"] = credit;
        line["currency"] = txn.currency;
        line["reference"] = reference;
        line["description"] = descriptionOf(txn);
        return line;
    };
    if (txn.type == "inflow") {
        lines.push_back(makeLine("101000", "Bank — Operating",
                                 txn.amountMinor - txn.feeMinor, 0));
        if (txn.feeMinor > 0) {
            lines.push_back(makeLine("710000", "Payment processing fees",
                                     txn.feeMinor, 0));
        }
        lines.push_back(makeLine("400000", "Customer receipts", 0,
                                 txn.amountMinor));
    } else {
        lines.push_back(makeLine("500000", "Payouts", txn.amountMinor, 0));
        if (txn.feeMinor > 0) {
            lines.push_back(makeLine("710000", "Payment processing fees",
                                     txn.feeMinor, 0));
        }
        lines.push_back(makeLine("101000", "Bank — Operating", 0,
                                 txn.amountMinor + txn.feeMinor));
    }
    return lines;
}

std::string glExportToCsv(const std::vector<ErpTxn>& txns,
                          const std::string& provider) {
    std::ostringstream os;
    os << "# MagmaPay GL journal export (" << provider << ")\n";
    os << "date,journal,account_code,account_name,debit_minor,credit_minor,"
          "currency,reference,description\n";
    for (const auto& txn : txns) {
        for (const auto& line : glLinesFor(txn, provider)) {
            os << csvEscape(line["date"].asString()) << ','
               << csvEscape(line["journal"].asString()) << ','
               << csvEscape(line["account_code"].asString()) << ','
               << csvEscape(line["account_name"].asString()) << ','
               << line["debit_minor"].asInt64() << ','
               << line["credit_minor"].asInt64() << ','
               << csvEscape(line["currency"].asString()) << ','
               << csvEscape(line["reference"].asString()) << ','
               << csvEscape(line["description"].asString()) << '\n';
        }
    }
    return os.str();
}

std::string recordsToCsv(const std::vector<Json::Value>& records) {
    std::set<std::string> keys;
    for (const auto& rec : records) {
        for (auto it = rec.begin(); it != rec.end(); ++it) {
            keys.insert(it.name());
        }
    }
    std::ostringstream os;
    bool first = true;
    for (const auto& key : keys) {
        if (!first) os << ',';
        first = false;
        os << csvEscape(key);
    }
    os << '\n';
    for (const auto& rec : records) {
        bool firstField = true;
        for (const auto& key : keys) {
            if (!firstField) os << ',';
            firstField = false;
            if (rec.isMember(key)) {
                os << csvEscape(jsonScalar(rec[key]));
            }
        }
        os << '\n';
    }
    return os.str();
}

}  // namespace magmapay::erp
