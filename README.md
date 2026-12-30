# MagmaPay

Multi-gateway payment orchestration platform for Ghana / West Africa:
merchant onboarding with KYC, a unified double-entry ledger, collections and
payouts across mobile money / banks / aggregators (Paystack, Flutterwave,
Hubtel) and on-platform B2B transfers, settlement, reconciliation, API keys,
webhooks, reports/statements and ERP exports — behind a merchant portal.

- Specification: [`docs/SPECIFICATION.md`](docs/SPECIFICATION.md)
- Build roadmap: [`docs/IMPLEMENTATION_PLAN.md`](docs/IMPLEMENTATION_PLAN.md)
- Gateway adapters: [`gateways/README.md`](gateways/README.md)

**Status: Phase 8 (Compliance, Security Hardening & Observability) implemented**
on top of Phases 0–7: tiered KYC lifecycle with document review and
transaction gating; sanctions/PEP screening on onboarding, activation and
payouts with deduped alerts; configurable transaction-monitoring rules;
SAR/STR case management with FIU export; Bank-of-Ghana regulatory returns
from versioned definitions with maker-checker approval and immutable
checksummed snapshots; immutable audit with PII redaction, retention
scrubbing and data-subject erasure; step-up TOTP on sensitive actions;
operator-assisted authenticator reset (secret never revealed) and
session-version revocation of outstanding JWTs; platform ops summary.
Portal gains Verification & KYC and Compliance console pages. Earlier:
scoped hashed API keys with step-up-TOTP lifecycle, HMAC-signed webhooks
with retry/backoff and dead-lettering, ERP connectors with JSON/CSV/GL
exports, settlement-policy admin + idempotent batch engine with
safeguarding verification, rail statement auto-match with break workflow,
FR-12 reports and an append-only audit trail. Later phases are tracked in
the implementation plan.

## Stack

| Layer | Choice |
|-------|--------|
| API | C++20 + Drogon (PostgreSQL + Redis clients, PromExporter/AccessLogger plugins) |
| Database | PostgreSQL 16 — **one shared logical DB for all merchants** (`merchant_id` row tenancy, PgBouncer, partitioned ledger) |
| Portal | Nuxt 4 + Vue 3 + Tailwind CSS v4 (`frontend/`), following the BusinessDesk design scheme |

## Quickstart (Docker Compose)

```sh
cp .env.example .env            # optional; defaults are fine locally
docker compose up -d postgres redis pgbouncer
psql "postgres://magmapay:magmapay@127.0.0.1:5432/magmapay" \
  -v ON_ERROR_STOP=1 -f migrations/001_foundation.sql \
                    -f migrations/002_identity_totp_ledger.sql \
                    -f migrations/003_gateway_seeds.sql \
                    -f migrations/004_phase3_inflow.sql \
                    -f migrations/005_phase4_payouts.sql \
                    -f migrations/006_phase6_settlement_recon_audit.sql \
                    -f migrations/007_phase7_apikeys_webhooks_erp.sql \
                    -f migrations/008_phase8_compliance.sql
docker compose --profile app up --build   # API :5555, portal :3000
curl localhost:5555/healthz
curl localhost:5555/readyz
```

## Build & run (backend, no Docker)

Prerequisites: CMake ≥ 3.16, a C++20 compiler, Drogon installed
(e.g. the `drogonframework/drogon` image/dev package), PostgreSQL 16 and
Redis reachable per `config.json`.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/test/MagmaPay_test     # unit tests
./build/MagmaPay               # loads ./config.json (or ../config.json from build/)
```

Configuration notes:

- `config.json` is canonical (local defaults); `config.docker.json` is the
  compose variant (service-name hosts) and is bind-mounted as `config.json`
  for the `app` service. `config.yaml` is intentionally unused.
- In production, inject real DB/Redis credentials and `TOTP_KEY`
  (Phase 1, Spec §12.1.1) from your secret manager — the committed values are
  local-development placeholders only. Never commit secrets. The TOTP
  encryption key and JWT signing secret can alternatively be supplied via
  the `MAGMAPAY_TOTP_KEY` / `MAGMAPAY_JWT_SECRET` environment variables
  (Phase 8); the TOTP path fails closed when no key is configured.
- TLS is terminated at the load balancer in the documented deployment;
  a direct HTTPS listener (`https: true` + `cert`/`key`) can be enabled in
  `config.json` where required.

## Phase 1 API (implemented)

Envelope: `{data, error, meta}`; errors carry `{code, message}`.

| Endpoint | Auth | Purpose |
|----------|------|---------|
| `POST /v1/auth/login` | — | Password login (merchant realm needs `merchantCode`; platform always TOTP). Returns a TOTP challenge — never a JWT — while 2FA is pending; enrollment secret returned once on first enrollment |
| `POST /v1/auth/verify-totp` | — | Complete 2FA; issues JWT with `mfa:true` |
| `GET /v1/auth/me` · `POST /v1/auth/logout` | JWT | Current identity / logout |
| `POST /v1/merchants` | platform `super_admin`/`operator` | Onboard merchant + GHS wallet + admin user (password generated + returned once when omitted) |
| `GET /v1/merchants` · `GET /v1/merchants/{id}` · `PATCH /v1/merchants/{id}/status` | platform / own-record | Lifecycle reads + status/KYC transitions |
| `POST /v1/ledger/transfers` | merchant `admin`/`finance` or platform finance | Internal wallet→wallet transfer (optional `feeBps` platform fee); requires `Idempotency-Key` header — Phase 4 fee |
| `POST /v1/ledger/reversals` | same | Compensating reversal of a succeeded transfer |
| `GET /v1/balance` | JWT | Wallet balances (merchant realm: own only) |
| `GET /v1/transactions` · `GET /v1/transactions/{id}` | JWT | Tenant-scoped, keyset-paginated reads; cross-tenant = 404 |
| `GET /v1/gateways` · `GET /v1/gateways/{id}` | platform | Gateway registry snapshot w/ capabilities, fees, limits, health (no secrets) — Phase 2 |
| `POST /v1/payments` · `GET /v1/payments` · `GET /v1/payments/{id}` | merchant `admin`/`finance` or platform | Inflow payments: idempotent create (routed to a rail, returns instruction), tenant-scoped reads — Phase 3 |
| `POST /webhooks/{gatewayId}` | rail signature | Webhook ingress: verify → normalize → idempotent apply (credit pending + fee + ledger + outbox `payment.succeeded`) — Phase 3 |
| `POST /v1/payouts` · `POST /v1/payouts/bulk` · `GET /v1/payouts` · `GET /v1/payouts/{id}` | merchant `admin`/`finance` or platform | Outflow payouts: reserve-debit (amount+fee, limits + rail-float gate), async worker dispatch/poll, failure reverses cleanly; `destinationType=internal` settles instantly — Phase 4 |
| `POST /v1/beneficiaries` · `GET /v1/beneficiaries` · `GET /v1/beneficiaries/{id}` · `DELETE /v1/beneficiaries/{id}` | merchant `admin`/`finance` or platform | Saved destinations with GH wallet/bank validation (DELETE soft-disables) — Phase 4 |
| `GET /v1/merchants/{id}/limits` · `POST /v1/merchants/{id}/limits` | platform (set: also merchant `admin`/`finance` own) | Per-merchant payout/transfer daily + per-txn limits, all-rails or per-rail — Phase 4 |

Gateway rails (Phase 2): MTN MoMo collection, Paystack, Flutterwave, Hubtel
and a deterministic mock behind one normalized adapter contract + policy
router with fallback. Provider HTTP is implemented against documented APIs;
live sandbox validation is still pending (see `gateways/README.md`).

Dev seeds (local only — rotate/disable anywhere real): platform admin
`admin@magmapay.local` / `Admin12345!` (migration 002), dev `custom_config.TOTP_KEY`
and `JwtBearer.JwtSecurityKey` in `config.json` (see `.env.example`).

## Frontend (portal)

```sh
cd frontend
npm install
npm run dev        # http://0.0.0.0:3000
npm run typecheck && npm run build
```

## Repository layout

```
controllers/        HTTP controllers (/healthz, auth, merchants, ledger, balance, transactions)
filters/ plugins/   AuthFilter/TenantFilter/RbacFilter; plugins (later phases)
core/               auth (JWT/TOTP/passwords/API keys), ledger engine, merchants, webhooks, http envelope, db tx utils
gateways/           rail adapters: contract + Paystack/Flutterwave/Hubtel stubs
workers/            async jobs (payouts, recon, settlement scheduler)
integrations/       ERP adapters (generic/Odoo/QuickBooks/Sage); KYC, screening connectors (later)
migrations/         versioned SQL, 001–007 (+ rollbacks)
models/             Drogon ORM model config (models/model.json)
frontend/           Nuxt merchant portal (BusinessDesk design scheme)
test/               Drogon test harness + unit tests
docs/               SPECIFICATION.md, IMPLEMENTATION_PLAN.md
```
