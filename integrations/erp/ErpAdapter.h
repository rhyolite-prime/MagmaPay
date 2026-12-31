#pragma once

// ERP adapter pattern (FR-11, Phase 7) — mirrors the gateway adapter
// approach: one canonical transaction shape in, provider-specific records
// out. Pure functions only (no DB/HTTP) so mapping is unit-testable;
// ErpService owns connections, sync logs and push/pull execution.
//
// Field mapping (FR-11.5): a merchant-supplied JSON object of
// {sourceField: erpField} renames top-level keys of the provider record
// after provider mapping (nested structures such as Odoo line_ids are not
// renamed in v1).

#include <json/json.h>
#include <cstdint>
#include <string>
#include <vector>

namespace magmapay::erp {

struct ErpTxn {
    std::string id;
    std::string type;    // inflow | payout | transfer | ...
    std::string status;
    int64_t amountMinor = 0;
    int64_t feeMinor = 0;
    std::string currency;
    std::string externalRef;
    std::string customerRef;
    std::string railId;
    std::string merchantId;
    std::string date;  // YYYY-MM-DD
};

bool validErpProvider(const std::string& provider);
std::string erpReferenceOf(const ErpTxn& txn);
int64_t erpNetMinor(const ErpTxn& txn);

// Maps one transaction to the provider's record shape, then applies the
// merchant field-mapping renames.
Json::Value mapTransaction(const ErpTxn& txn, const std::string& provider,
                           const Json::Value& fieldMapping);

// Double-entry journal lines for GL export (inflow/payout only).
std::vector<Json::Value> glLinesFor(const ErpTxn& txn,
                                    const std::string& provider);
std::string journalNameFor(const std::string& provider);

// CSV rendering of GL lines for a set of transactions.
std::string glExportToCsv(const std::vector<ErpTxn>& txns,
                          const std::string& provider);

// CSV rendering of mapped records (union of keys, sorted header).
std::string recordsToCsv(const std::vector<Json::Value>& records);

// Major-unit decimal string for providers that want amounts as numbers
// encoded in JSON strings (QuickBooks TotalAmt), e.g. 1050 -> "10.50".
std::string minorToMajorString(int64_t minor);

}  // namespace magmapay::erp
