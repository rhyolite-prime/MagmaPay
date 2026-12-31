#pragma once

#include "../auth/Identity.h"
#include <drogon/utils/coroutine.h>
#include <json/json.h>
#include <string>

namespace magmapay::ops {

// Phase 9 (Spec §8.1): the hourly maintenance tick and its on-demand twin.
//   * ensures future monthly partitions exist for the append-only tables
//     (ledger_entry, audit_log) so inserts never fall into the default
//     partition once the pre-created window lapses;
//   * refreshes the daily reporting rollup over a trailing window (late
//     status flips are absorbed by recomputing the last N days);
//   * prunes aged operational rows in bounded batches — delivered webhooks,
//     dead-lettered deliveries (longer horizon), published outbox events
//     and ERP sync logs. Financial/audit records are never pruned here
//     (retention scrubbing is the compliance path; ledger archiving is by
//     partition detach under the archive policy in docs/OPERATIONS.md).
//
// Callable by the system tick (empty IdentityCtx) and by platform ops roles
// via POST /v1/admin/ops/maintenance/run. Every run is audited.
drogon::Task<Json::Value> runMaintenanceTick(const auth::IdentityCtx& ctx,
                                             const std::string& ipAddress);

}  // namespace magmapay::ops
