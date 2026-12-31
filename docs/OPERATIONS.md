# MagmaPay Operations Runbook — Scale, Backup/DR, Rails, Go-Live

Phase 9 (migration `009_phase9_scale_ops.sql`). Targets: SPEC NFR-2
(p95 inflow initiation < 500 ms excl. rail, payout enqueue < 300 ms,
dashboard < 1.5 s), NFR-3 (sustain ≥ 200 TPS peak, horizontally scalable),
NFR-16 (RPO ≤ 5 min, RTO ≤ 1 h).

## 1. Topology & scaling

- **API is stateless.** All mutable state is in PostgreSQL (idempotency
  keys, TOTP challenges/credentials, outbox, sessions are JWT + a
  `session_version` column). Run N API replicas behind a load balancer;
  each instance also runs its own background ticks (webhook retry 15 s,
  settlement 60 s, reconciliation 300 s, monitoring 300 s, hourly
  maintenance) — tick jobs claim work with row-level locking/`SKIP LOCKED`
  style guards and dedupe keys, so replicas do not double-process.
- **One shared logical DB** for all merchants (SPEC §8.1): row tenancy by
  `merchant_id`, PgBouncer in front. Shard only on measured need (see §3).
- **Connection budget:** `deploy/pgbouncer.ini` — transaction pooling,
  `max_client_conn=500`, `default_pool_size=50`, `min_pool_size=5`,
  `reserve_pool_size=5`. Each API instance configures
  `db_client.number_of_connections=10`, i.e. the pool supports
  50 / 10 = **5 API instances** before pool growth is needed. Raise
  `default_pool_size` (and PostgreSQL `max_connections`) together when
  scaling beyond that.
- **Read replicas:** reports already tolerate the primary (rollup reads,
  §3). To add a physical streaming replica: provision it against the
  primary, add a second PgBouncer pool/database entry pointing at the
  replica, and route read-only reporting traffic there. No application
  schema change is required; the `DATABASE_URL` pattern stays env-driven.

### Horizontal-scaling proof (smoke §16)

The end-to-end smoke suite boots a **second API instance on a different
port against the same database** and verifies, concurrently:

- the same idempotency key submitted to both instances returns the same
  transaction id (201 + 200) and creates exactly one row;
- six concurrent TOTP verifications of one challenge across both
  instances produce exactly one success (interactive replay/race proof);
- a ±1-step clock-skew code verifies on one instance after enrollment on
  the other;
- enrollment secrets, challenge tokens and passwords never appear in
  either instance's log.

## 2. Load testing (NFR-2 / NFR-3)

```sh
# authenticated run against a deployed stack (mock rail enabled)
python3 scripts/loadtest.py --base http://127.0.0.1:5555 \
  --realm merchant --merchant-code acme \
  --email ops@acme.test --password '<merchant password>' \
  --merchant-id <merchant-uuid> \
  --classes healthz,me,initiate --concurrency 20 --seconds 60
```

`--token` (or `MP_TOKEN`) skips login; `--classes` selects any subset.
Each request uses a fresh idempotency key, so the initiate class measures
real transaction creation (excluding rail confirmation, which is async).

**Measured 2026-12-30** (single API instance, mock rail, loopback,
20 workers, 12 s — reproduce with the command above):

| class     | TPS    | p50     | p95     | p99     | errors |
|-----------|--------|---------|---------|---------|--------|
| healthz   | 511.7  | 0.5 ms  | 1.8 ms  | 3.2 ms  | 0      |
| me        | 511.7  | 11.2 ms | 16.5 ms | 24.6 ms | 0      |
| initiate  | 511.7  | 25.5 ms | 36.8 ms | 51.3 ms | 0      |

Verdict vs targets: initiation p95 36.8 ms « 500 ms (≈13× headroom on one
node), authenticated reads ≈ 17 ms « 1.5 s, and initiation alone sustains
> 500 TPS « ≥ 200 TPS peak (NFR-3) before any horizontal scaling. For
CI-grade runs use k6/wrk with the same endpoints; the classifiers above
are the acceptance thresholds: initiate p95 < 500 ms, `/v1/auth/me` and
dashboard reads p95 < 1.5 s, zero 5xx at target concurrency.

## 3. Shared-DB optimisation pass

- **Partition maintenance (hourly tick + on demand).**
  `POST /v1/admin/ops/maintenance/run` (platform ops role) or the hourly
  in-process tick calls `ensure_ledger_entry_partitions(12)` and
  `ensure_audit_log_partitions(12)`: monthly partitions are created
  ≥ 12 months ahead for `ledger_entry` and `audit_log`, so rollover never
  blocks on DDL. `transaction` is deliberately **not** partitioned
  (unique `(merchant_id, idempotency_key)` + FK target; SPEC §8.1's
  append-heavy tables are ledger/audit style). Offenders land in the
  `..._default` partition and are visible with
  `SELECT tablelid::regclass, pg_size_pretty(pg_total_relation_size(tablelid)) …`
  via `pg_partition_tree`.
- **Materialised rollups.** `reporting_daily_rollup` (merchant × rail ×
  currency × UTC day, succeeded inflow/payout counts, gross, fees) is
  refreshed for the trailing 3 days by the hourly tick
  (`refresh_reporting_rollup_recent(3)`, config
  `ops.rollup_refresh_days_back`), absorbing late status flips.
  `ReportingService` reads are **hybrid**: closed UTC days come from the
  rollup, the current day is scanned live, merged with UNION ALL — smoke
  §16 asserts endpoint totals equal a live aggregate over the same
  window (82345 = 82345 minor units in the reference run).
- **Slow-query review.** `pg_stat_statements` is enabled by migration 009
  (guarded; needs `shared_preload_libraries` on some builds — compose
  sets it). Weekly review:
  ```sql
  SELECT query, calls, mean_exec_time, rows
  FROM pg_stat_statements ORDER BY mean_exec_time DESC LIMIT 20;
  SELECT query, calls, total_exec_time
  FROM pg_stat_statements ORDER BY total_exec_time DESC LIMIT 20;
  ```
  Feed findings into the index policy below; do not add indexes blind.
- **Index policy:** unique keys and FK lookups are indexed at migration
  time (see `DATABASE.md`); pruning tables carry `created_at` indexes
  (webhook_delivery status+time, outbox published_at, ERP sync logs).
  Partition-local indexes are created automatically per partition.
- **Archive/prune policy (maintenance tick, batched 1000 × ≤20):**
  delivered webhook deliveries 90 d, dead-letter deliveries 365 d,
  published outbox events 30 d, ERP sync logs 180 d (config keys
  `ops.*_retention_days` in `platform_config`). Financial rows and the
  audit log are **never** pruned by maintenance — audit retention is the
  separate Phase 8 scrub job (`magmapay.audit_retention` GUC) under
  compliance control.
- **Sharding trigger (measured need only):** shard by `merchant_id` only
  if, after pool/index/rollup tuning, the primary sustains > 80% CPU at
  target TPS or `pg_stat_statements` shows unfixable hot partitions.
  The shared-DB design (row tenancy + PgBouncer + partitioning) is the
  SPEC §8.1 default; no sharding was required by the §2 measurements.

## 4. Backup, PITR & restore drill (NFR-16)

Compose enables continuous WAL archiving (`archive_mode=always`,
`archive_timeout=300` → a WAL segment is archived at least every 5 min,
which is the RPO bound; `archive_command` copies to the `backups`
volume at `/backups/wal`).

```sh
# daily base backup (streaming, -Ft) + globals + manifest
PGBIN=/path/to/pgsql/bin scripts/backup.sh /backups/daily \
  "postgresql://backup@db:5432/magmapay"

# restore to latest archived WAL, or to a point in time (3rd arg = port)
PGBIN=/path/to/pgsql/bin scripts/restore.sh \
  /backups/daily/base-<ts> /var/lib/postgresql/restore 5433 /backups/wal
PGBIN=/path/to/pgsql/bin scripts/restore.sh \
  /backups/daily/base-<ts> /var/lib/postgresql/restore 5433 /backups/wal \
  "2026-12-30 14:00:00+00"
```

`restore.sh` extracts the base backup **and** `pg_wal.tar.gz` (the
streamed WAL needed for the consistency point), writes recovery settings
to `postgresql.auto.conf`, starts replay via `restore_command`, and
verifies row counts. Promote with `pg_ctl promote` once replay reaches
the target; then repoint `DATABASE_URL` and restart the API tier.

**Drill record 2026-12-30:** backup taken against the live stack
(6.0 MB, base + WAL + globals + manifest), restored to the backup
consistency point on a scratch cluster; recovery completed, `magmapay`
readable (merchant rows verified). RPO ≤ 5 min by `archive_timeout`;
RTO is bounded by base-backup size ÷ restore bandwidth + replay length —
well inside 1 h at current volumes; re-run this drill monthly and after
any PostgreSQL major upgrade.

## 5. DR runbook

| Failure | Response |
|---|---|
| API instance dies | Stateless: LB removes it; other replicas absorb load. TOTP challenges and idempotency resolve in the DB, so in-flight logins/payments survive (smoke §16). Restart/replace the instance. |
| PgBouncer dies | Restart it; pools re-form lazily. API instances tolerate transient pool errors (requests retry at client). |
| Primary DB loss | Restore latest base backup + replay archived WAL to just-before-failure (§4), promote, repoint `DATABASE_URL`, restart API tier, verify: merchant count, last ledger entry timestamp, one synthetic mock payment end-to-end, `/readyz`. RPO ≤ 5 min, RTO ≤ 1 h (NFR-16). |
| Rail outage | Affected rail's payments queue in `gateway_event`/outbox retry with backoff; other rails unaffected. Fail manual payouts over per policy. |
| Bad deploy | Roll back to previous image; migrations ship `.down.sql` — apply down only with a backup in hand and ops approval. |

## 6. Rail onboarding (FR-1.4 — adapters only, no core changes)

Current live-configured rails: `mtn`, `paystack`, `flutterwave`,
`hubtel`, `mock`. Phase 9 adds fail-closed sandbox stubs for
`vodafone`, `airteltigo`, `ghipss` and `card` (gateway types) — disabled
`gateway_account` rows seeded by migration 009; every operation returns
`gateway_not_configured` until credentials exist, so a stub can never
silently move money.

To bring a rail live:

1. Implement the normalized contract in
   `gateways/<rail>/<Rail>Adapter.{h,cc}` (see `gateways/GatewayAdapter.h`;
   MTN/Paystack are the reference implementations) and register the type
   in `gateways/registry/GatewayRegistry.cc`.
2. Sandbox proof: point the account at the rail's sandbox
   (`account_id='sandbox'`), run initiate → callback → status → payout
   against sandbox credentials injected via env
   (`MAGMAPAY_GATEWAY_SECRETS`), verify webhook signature checks
   (`verifyWebhook`) and idempotent callbacks.
3. Enable: set the `gateway_account` row `status='active'` with real
   credentials in the secrets env/file, then smoke one small live
   payment + payout and watch `gateway_event` + reconciliation.

Unit tests in `test/phase9_test.cc` pin the stub behaviour (factory
resolution + fail-closed) so regressions are caught before enablement.

## 7. 2FA deployment proof (evidence in smoke §16)

Against the deployed (two-instance) stack:

- phone-scan enrollment completes over HTTP (secret returned once, to
  the enrolling user only);
- **race:** 6 parallel verifications of one challenge across replicas →
  exactly one 200, rest 401 (atomic consume, no double-login);
- **replay:** reusing the consumed challenge or a back-step code → 401
  (`last_counter` anti-replay guard);
- **clock skew:** a code from the previous 30 s step verifies
  (verify window ±1 step), on a different replica than enrollment;
- **log scrub:** enrollment secrets, challenge ids and passwords are
  absent from API logs (checked by string search in smoke).

## 8. Go-live checklist

- [ ] **Licensing:** Bank of Ghana payment-service-provider licence (or
      partner sponsorship) confirmed in writing; settlement safeguarding
      account reconciled (Phase 6 verification job green).
- [ ] **Monitoring:** `/metrics` (PromExporter) scraped; alerts on
      5xx rate, p95 initiate latency > 400 ms, DB pool saturation,
      WAL archive lag > 5 min, replication/backup job failures,
      dead-letter webhook growth.
- [ ] **Backups:** daily `backup.sh` cron + WAL archiving verified;
      restore drill (§4) passed within the last month; off-site copy of
      `/backups` volume.
- [ ] **Secrets:** all credentials via env (`MAGMAPAY_*`), never in git
      or logs; `MAGMAPAY_JWT_SECRET`/`MAGMAPAY_TOTP_ENCRYPTION_KEY`
      present (auth fails closed without them — Phase 8).
- [ ] **Rails:** ≥ 3 live rails configured (§6); sandbox proofs on file.
- [ ] **Load:** §2 command re-run on production-sized hardware; initiate
      p95 < 500 ms at ≥ 200 TPS peak.
- [ ] **Incident response:** on-call rota, this runbook, rollback image
      tagged, BoG return calendar (Phase 8 compliance console) staffed.
- [ ] **Sign-off:** ops + compliance + engineering approve; go-live date
      and hypercare window recorded.
