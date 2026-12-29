# Migrations

Versioned SQL migrations for the single shared PostgreSQL database
(no database/schema per merchant — see `docs/SPECIFICATION.md` §8.1).

| File | Contents |
|------|----------|
| `001_foundation.sql` | Phase 0 base schema: `merchant`, `merchant_user`, `wallet`, `gateway`, `settlement_policy`, `settlement_batch`, `safeguarding_account`, `transaction`, monthly-partitioned `ledger_entry` |
| `001_foundation.down.sql` | Rollback (local resets only) |
| `002_identity_totp_ledger.sql` | Phase 1: portal identity/TOTP tables, ledger chart-of-accounts widening |
| `003_gateway_seeds.sql` | Phase 2: seeded gateway rails + fee schedule |
| `004_phase3_inflow.sql` | Phase 3: inflow columns on `transaction`, `outbox_event`, default 2h settlement policy |
| `005_phase4_payouts.sql` | Phase 4: `beneficiary`, `merchant_limit`, `payout_batch`, payout snapshot columns, rail-float safeguarding accounts |
| `*.down.sql` | Rollbacks (local resets only) |

## Apply

```sh
psql "$DATABASE_URL" -v ON_ERROR_STOP=1 -f migrations/001_foundation.sql
```

Local default: `postgres://magmapay:magmapay@127.0.0.1:5432/magmapay`
(or `docker compose up -d postgres`, then apply against port 5432).

## Conventions

- Money = integer minor units (`*_minor`, pesewas); never float/numeric money.
- Every merchant-owned row carries `merchant_id NOT NULL`; queries must be
  tenant-scoped and time-bounded (partition pruning on `ledger_entry`).
- `ledger_entry` is append-only — corrections are reversing entries.
- New monthly `ledger_entry_YYYY_MM` partitions must be created ahead of time
  (the `ledger_entry_default` partition catches stragglers meanwhile).
- `pg_stat_statements` needs `shared_preload_libraries=pg_stat_statements`
  (already set in `docker-compose.yml`); the migration tolerates its absence.
- After applying, (re)generate ORM models if needed:
  `drogon_ctl create model` (tables are pre-listed in `models/model.json`).
- Each migration ships a `.down.sql`; CI applies up migrations on a clean DB.
