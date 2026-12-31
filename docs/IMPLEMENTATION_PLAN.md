# MagmaPay — Implementation Plan

> Companion to `SPECIFICATION.md`. This plan is **aligned to the existing
> C++/Drogon codebase** in this repository and targets the **Ghana / West
> Africa** market. It is a phased build with runnable milestones. No code is
> written in this document — it is the execution roadmap.
>
> **Confirmed decisions:** MagmaPay holds customer funds as an EPSP with
> safeguarding; settlement schedules are configurable (for example, every
> 2 hours); all merchants share one logical PostgreSQL database with row-level
> tenancy and optimisation (Spec §8.1); Paystack, Flutterwave, and Hubtel adapter
>> stubs already exist under `gateways/` and are completed/validated in Phase 2. The
> merchant portal frontend uses the **BusinessDesk design scheme** (Nuxt 4/Vue 3/
> Tailwind v4 shared layer, deep-green/amber brand tokens — see Phase 5), and human
> login uses **TOTP two-factor authentication** modelled on BusinessDesk's tenant
> TOTP implementation (Spec §12.1.1), built in Phase 1 and hardened in Phase 8.

---

## Table of Contents

1. [Engineering Principles](#1-engineering-principles)
2. [Tech Stack Decisions](#2-tech-stack-decisions)
3. [Repository & Module Structure](#3-repository--module-structure)
4. [Build Phases Overview](#4-build-phases-overview)
5. [Phase 0 — Foundation](#5-phase-0--foundation)
6. [Phase 1 — Identity, Tenancy & Ledger Core](#6-phase-1--identity-tenancy--ledger-core)
7. [Phase 2 — Gateway Adapter Framework](#7-phase-2--gateway-adapter-framework)
8. [Phase 3 — Inflow & Webhooks](#8-phase-3--inflow--webhooks)
9. [Phase 4 — Payouts, Internal Transfers & Beneficiaries](#9-phase-4--payouts-internal-transfers--beneficiaries)
10. [Phase 5 — Merchant Portal](#10-phase-5--merchant-portal)
11. [Phase 6 — Reconciliation, Settlement & Reporting](#11-phase-6--reconciliation-settlement--reporting)
12. [Phase 7 — API Keys, Webhooks-out & ERP Integrations](#12-phase-7--api-keys-webhooks-out--erp-integrations)
13. [Phase 8 — Compliance, Security Hardening & Observability](#13-phase-8--compliance-security-hardening--observability)
14. [Phase 9 — Launch, Scale & DR](#14-phase-9--launch-scale--dr)
15. [Database Schema & Migrations](#15-database-schema--migrations)
16. [Risks & Mitigations](#16-risks--mitigations)
17. [Definition of Done & Milestones](#17-definition-of-done--milestones)

---

## 1. Engineering Principles

1. **Configuration over code for rails.** Adding a gateway never touches core.
2. **Ledger is the single source of truth.** All money movement is a posted,
   immutable double-entry. External rails are eventually-consistent and reconciled.
3. **Idempotency everywhere.** Every mutating call carries an idempotency key;
   duplicate delivery is safe.
4. **Fail safe, not fail loud.** On rail failure, reverse cleanly; never leave a
   dangling balance.
5. **Tenant isolation by construction.** Merchant context enforced at the data
   layer, not just the UI.
6. **Customer funds are safeguarded.** Wallet balances are liabilities backed by
   segregated pool/nostro assets; safeguarding breaks halt releases.
7. **Settlement is configuration.** Schedules (e.g., every 2 hours) are policy
   data evaluated by a scheduler, never hardcoded timers.
8. **One shared database, optimised.** No database/schema per merchant; use
   `merchant_id` isolation, PgBouncer, targeted indexes, partitioning, and read
   replicas/rollups where measurements justify them.
9. **Reuse BusinessDesk frontend & auth patterns.** The portal adopts BusinessDesk's
   Nuxt/Tailwind design system; logins use its TOTP model (no JWT before verification).
10. **Observability is not optional.** Logs/metrics/traces from day one.

---

## 2. Tech Stack Decisions

| Concern | Choice | Rationale / Notes |
|---------|--------|-------------------|
| HTTP framework | **Drogon** (already in repo) | Async C++, built-in ORM, filters, plugins, test harness |
| Language | C++17/20 | Repo CMake sets ≥17 (see `CMakeLists.txt`) |
| Database | **PostgreSQL (one shared logical DB)** | System of record for all merchants; row-level tenancy via `merchant_id`; strong constraints; JSONB for config |
| Connection pooling | **PgBouncer** (transaction mode) | Bounds DB connections from stateless app/worker replicas |
| Settlement scheduler | Drogon `SchedulerPlugin` + worker | Evaluates configurable settlement policies (e.g., every 2 hours) and safeguarding checks |
| ORM / data | Drogon ORM + hand-written SQL for ledger invariants | Use migrations for schema |
| Cache / queue | **Redis** | Idempotency, rate-limit, pub/sub, job streams |
| Async broker | Redis Streams (start) → NATS/RabbitMQ if needed | Decouples payout/recon/webhook workers |
| Auth | **TOTP 2FA** + JWT (portal, HttpOnly cookie via BFF), API keys (hashed), HMAC webhooks | BusinessDesk tenant-TOTP model (§12.1.1); `filters/` in Drogon, `/api/auth/*` in the Nuxt BFF |
| Frontend | **Nuxt 4 + Vue 3 + TypeScript + Tailwind CSS v4** (`frontend/`) | Adapted from BusinessDesk `layers/shared` + `layers/modules/auth`; ECharts charts, Lucide icons, local `qrcode` generation |
| Secrets | Vault / cloud KMS | Credential refs only in `gateway` config |
| Metrics | Prometheus (`PromExporter` plugin already configured) | |
| Access logs | Drogon `AccessLogger` plugin (already configured) | |
| Build | CMake + `drogon_ctl` codegen | `models/model.json` drives ORM models |
| Tests | Drogon test (`test/test_main.cc`) + doctest/Catch2 | |
| Deploy | Containers + LB; k8s or VM | Stateless app tier |

> The `config.json` already wires `PromExporter` and `AccessLogger` plugins and
> PostgreSQL/Redis client stubs — reuse them.

---

## 3. Repository & Module Structure

Extend the existing Drogon layout (already has `controllers/`, `filters/`,
`plugins/`, `models/`, `views/`, `test/`):

```
MagmaPay/
├── CMakeLists.txt
├── config.json / config.yaml        # Drogon config (TLS, db, redis, plugins)
├── main.cc                          # app bootstrap (listeners, plugins)
├── controllers/
│   ├── AuthCtrl.cc                  # login, TOTP challenge/verify, token issue
│   ├── MerchantCtrl.cc              # onboarding, profile, settings
│   ├── PaymentCtrl.cc               # inflow (FR-4)
│   ├── PayoutCtrl.cc                # outflow (FR-5)
│   ├── TransferCtrl.cc              # internal B2B (FR-6)
│   ├── TransactionCtrl.cc           # list/detail (FR-3.6, FR-9.2)
│   ├── BalanceCtrl.cc               # wallet balances (FR-3)
│   ├── ApiKeyCtrl.cc                # API key mgmt (FR-8)
│   ├── StatementCtrl.cc             # statements/reports (FR-12)
│   ├── WebhookCtrl.cc               # merchant webhook subs (FR-10)
│   ├── GatewayCtrl.cc               # gateway registry (FR-15.1)
│   ├── ComplianceCtrl.cc            # KYC/AML cases (FR-16)
│   └── AdminCtrl.cc                 # ops console (FR-15)
├── filters/
│   ├── AuthFilter.cc                # JWT / API-key verification
│   ├── RbacFilter.cc               # role/scope checks
│   ├── TenantFilter.cc             # merchant context isolation
│   ├── RateLimitFilter.cc          # per-key/merchant limits
│   └── IdempotencyFilter.cc        # idempotency key handling
├── plugins/
│   ├── (PromExporter, AccessLogger already configured)
│   ├── GatewayHealthPlugin.cc      # rail liveness (FR-1.7)
│   └── SchedulerPlugin.cc          # recon/settle/report cron (FR-7, FR-12)
├── models/
│   ├── model.json                   # Drogon ORM config (extend with tables)
│   └── *.h / *.cc                   # generated + custom models
├── core/
│   ├── ledger/                      # double-entry engine (FR-3)
│   ├── auth/                        # TOTP service: RFC 6238, AES-256-GCM secrets, challenges
│   ├── routing/                     # adapter selection (FR-1.5)
│   ├── fees/                        # fee calculation (FR-1.8)
│   ├── idempotency/                 # Redis-backed (NFR-5)
│   └── events/                      # event bus → webhooks/notifications
├── gateways/                        # adapter implementations (FR-1.2)
│   ├── GatewayTypes.h               # canonical request/status/event types
│   ├── GatewayAdapter.h             # normalized contract
│   ├── registry/GatewayRegistry.cc  # config-driven registry (FR-1.1)
│   ├── paystack/ flutterwave/ hubtel/ # aggregator stubs (present; complete in Phase 2)
│   ├── mtn/  vodafone/  airteltigo/ # direct MoMo adapters
│   ├── ghipss/                      # GIP/bank adapter
│   └── card/                        # card PSP adapter
├── integrations/
│   ├── erp/                         # Odoo/QuickBooks/Sage adapters (FR-11)
│   ├── kyc/                         # KYC provider
│   └── screening/                   # sanctions/PEP
├── workers/                         # async consumers (payout/recon/webhook)
├── migrations/                      # versioned SQL
├── frontend/                        # merchant portal (Nuxt 4, BusinessDesk scheme)
│   ├── app/                         # layouts/pages/components + app.config.ts (brand tokens)
│   ├── layers/shared/               # design system adapted from BusinessDesk
│   ├── layers/modules/auth/         # auth layout + login/TOTP screen pattern
│   └── server/api/auth/             # BFF proxy to Drogon + local QR generation
├── test/                            # Drogon tests + contract tests
└── docs/                            # SPECIFICATION.md, this file
```

> Portal UI: a Nuxt 4 app in `frontend/`, adapted from BusinessDesk's **shared
> design-system layer + auth layer only** (legacy BusinessDesk ERP/core-banking
> layers are not mounted), rebranded to MagmaPay via `app.config.ts`. The Nuxt
> server acts as a same-origin BFF (`/api/*` → Drogon) so JWT/TOTP cookies stay
> HttpOnly. The API is built first (Phases 1–4); the design-system scaffold lands
> in Phase 0 and the full portal in Phase 5.

---

## 4. Build Phases Overview

| Phase | Theme | Key deliverable | Spec refs |
|-------|-------|-----------------|-----------|
| 0 | Foundation | Buildable Drogon app, DB/Redis, CI, schema bootstrap | NFR, §15 |
| 1 | Identity & Ledger | Auth + TOTP 2FA, tenancy, double-entry ledger, balances | FR-2/3, §8, §12.1.1 |
| 2 | Adapter Framework | Registry + contract + MTN/mock + completed aggregator stubs | FR-1, §7 |
| 3 | Inflow & Webhooks | Payments, webhook ingress, credit | FR-4, FR-10 |
| 4 | Payouts & Transfers | Outflow, beneficiaries, internal B2B, reversals | FR-5/6 |
| 5 | Merchant Portal | Dashboard, transactions, payouts UI (BusinessDesk design scheme) | FR-9 |
| 6 | Recon & Reporting | Reconciliation, configurable settlement, statements/reports | FR-7/12 |
| 7 | API Keys, Webhooks-out, ERP | Key mgmt, event webhooks, ERP connectors | FR-8/10/11 |
| 8 | Compliance & Hardening | KYC/AML, screening, audit, security | FR-13/16, §12 |
| 9 | Launch & Scale | DR, load, monitoring, go-live | NFR, §15/16 |

Each phase ends in a **runnable, demoable** build (Definition of Done, §17).

---

## 5. Phase 0 — Foundation

**Goal:** A buildable, testable Drogon service wired to PostgreSQL + Redis,
with CI and the base schema.

**Status:** implemented in the repo (see `README.md`) — canonical
`config.json` (+ docker variant), `/healthz` + `/readyz`, Phase 0 migration,
CMake wiring, CI/Docker/Compose assets, and the Nuxt portal scaffold.
Frontend typecheck/build and the migration were validated locally; the C++
build + `/healthz` smoke run in CI (this dev sandbox has no Drogon/CMake).

**Tasks**
- Finalize `config.json`/`config.yaml`: TLS, PostgreSQL client, Redis client,
  `PromExporter` + `AccessLogger` plugins (already present — enable/verify).
- Add `drogon_ctl`-driven ORM via `models/model.json`; define first migration
  for `merchant`, `wallet`, `transaction`, `ledger_entry`, `gateway`,
  `settlement_policy`, `settlement_batch`, and `safeguarding_account`.
- Provision **one shared logical PostgreSQL database** for all merchants. Enable
  `pg_stat_statements`, configure PgBouncer locally, and adopt the index,
  partitioning, and query standards in §15 / Spec §8.1 from the first migration.
- Set up CMake modules for `core/`, `gateways/`, `workers/`, `integrations/`.
- CI: cmake build + run `MagmaPay_test`; container image build.
- Health endpoint `/healthz`; structured logging.
- Docker Compose for local Postgres + Redis.

- Scaffold `frontend/` from BusinessDesk shared + auth layers (Nuxt 4/Vue 3/
  Tailwind v4; MagmaPay brand tokens in `app.config.ts`); CI runs frontend
  typecheck + build alongside the C++ build/test.

**Exit criteria:** `curl /healthz` returns OK; tests run green in CI; DB/Redis connect.

---

## 6. Phase 1 — Identity, Tenancy & Ledger Core

**Goal:** Merchants can be created, authenticated, and hold balances that move
correctly via immutable double-entry postings.

**Status:** implemented in the repo (backend + portal login wiring) —
`AuthFilter`/`TenantFilter`/`RbacFilter`, `AuthService` (platform + merchant
realms, BusinessDesk TOTP model: challenge login, enrollment, replay/attempt
guards, hourly cleanup timer in `main.cc`), `JwtService` (HS256, `mfa` claim),
`MerchantCtrl` onboarding, `LedgerService` (idempotent double-entry transfers
+ reversals), `BalanceCtrl`, read-only `TransactionCtrl`, migration
`002_identity_totp_ledger` (+ rollback), and unit tests for crypto/password/
TOTP (incl. RFC 6238 vectors). Deviations from the task list as written:
idempotency and rate limiting are enforced at the service layer (ledger
`request_hash` keys; PostgreSQL TOTP budgets) rather than as
`IdempotencyFilter`/`RateLimitFilter`. Validation: migration 001↔002
up/down cycle exercised on real PostgreSQL (incl. duplicate-idempotency
rejection and NULL-wallet platform lines); frontend typecheck/build and BFF
auth smoke pass. **C++ compile/runtime not yet validated** — this sandbox
has no Drogon/CMake/OpenSSL headers; first CI/container build is the gate.
DB-backed integration tests (cross-tenant fail-closed, ledger invariants
end-to-end) land with that CI Postgres service.

**Tasks**
- `AuthFilter`, `RbacFilter`, `TenantFilter`, `IdempotencyFilter`, `RateLimitFilter`.
- `MerchantCtrl` onboarding (FR-2.1–2.7); `merchant_user` + roles.
- **Shared-DB tenancy guardrails:** every merchant-owned table/query carries
  `merchant_id`; `TenantFilter` sets tenant context; repositories must not accept
  client-supplied tenant IDs; cross-tenant tests are mandatory.
- JWT auth + **TOTP 2FA for all portal logins (BusinessDesk model, NFR-7, Spec
  §12.1.1):** password login never issues a JWT while a TOTP challenge is pending.
  Five-minute single-use challenge (only its SHA-256 hash stored); enrollment
  secret returned **once** (QR + manual base32) only on first enrollment;
  secrets AES-256-GCM encrypted (random nonce, AAD bound to user+merchant) under a
  **separate** `TOTP_KEY` (Vault/KMS-injected, never the JWT key, never committed;
  fail closed if missing/wrong). RFC 6238 SHA-1, 6 digits, 30 s step, ±1 skew;
  ≤5 attempts/challenge; per-user begin/verify budgets (10 per 5 min) enforced in
  PostgreSQL across replicas; `last_counter` replay rejection; JWT carries signed
  `mfa: true` and `AuthFilter` rejects password-only tokens when policy requires.
- TOTP migrations (`user_totp_credential/challenge/rate_limit`, adapted from
  BusinessDesk `004_tenant_totp.sql` keyed by subject type/id) + scheduled cleanup
  of expired challenges/rate-limit windows.
- **Ledger engine** (`core/ledger`): post(entry), transfer(from,to,amount),
  reverse(id); enforces debit=credit, no in-place edits (FR-3.1–3.7).
- Model customer-funds liabilities and safeguarded pool/nostro assets as distinct
  ledger accounts; settlement/payout release checks safeguarding status (FR-3.8–3.9).
- `BalanceCtrl`, `TransactionCtrl` (read).
- Migrations for all core tables (§15).
- Unit tests for ledger invariants (debit≠credit rejected, negative balance guard).

**Exit criteria:** A merchant created via API; a manual ledger transfer posts
correctly; balances reconcile; idempotent re-post is a no-op. Cross-tenant reads
fail closed; safeguarding liability/asset pair reconciles. A portal user can enroll
a TOTP authenticator and log in only after verification; replayed codes and
password-only JWTs are rejected.

---

## 7. Phase 2 — Gateway Adapter Framework

**Goal:** The configuration-driven multi-gateway backbone exists, proven with MTN,
a mock rail, and completed Paystack/Flutterwave/Hubtel aggregator adapters.

**Status:** implemented in the repo — coroutine `GatewayAdapter` contract +
`GatewayError` taxonomy, `GatewayRegistry` (factory, DB loader, JSON
overrides, health counters, snapshot API), `GatewayRouter` (policy ranking +
retryable fallback), `GatewayHealthPlugin` (60s probes), MTN MoMo Collection
adapter (OAuth token cache, request-to-pay, status, callback parse), completed
Paystack/Flutterwave/Hubtel HTTP adapters, deterministic `MockGatewayAdapter`,
`GET /v1/gateways` admin reads, migration 003 (gateway seeds + `account_id`),
and contract tests (factory, ranking/limits/health exclusion, fallback,
webhook HMAC vectors, MTN/Hubtel helpers, secret-free snapshot). Secrets
resolve from `MAGMAPAY_SECRET_<REF>` env vars behind `resolveSecret`
(Vault/KMS in Phase 8). Validation: migration 001→003 cycle on real
PostgreSQL; C++ audit (include/definition checks). **Not yet validated:**
C++ compile (no Drogon toolchain in sandbox — CI is the gate) and live
provider sandboxes (no credentials available; per FR-1.11 rails stay
sandbox-pending until initiate→webhook→status flows are exercised).

**Tasks**
- Define `GatewayAdapter` normalized contract (§7).
- `GatewayRegistry` loaded from `gateway` table + YAML overrides (FR-1.1, 1.3).
- Normalizer → canonical status enum (FR-1.9).
- Router with cost/health/limit scoring + fallback (FR-1.5, 1.6).
- `GatewayHealthPlugin` liveness/metrics (FR-1.7).
- Implement **MTN MoMo** adapter (OAuth + collections + webhook verify) (FR-1.4).
- Complete the existing stubs in `gateways/paystack/`, `gateways/flutterwave/`,
  and `gateways/hubtel/`: validate Ghana endpoints/auth/status mappings and
  webhook signatures against provider sandbox documentation, then implement the
  HTTP/JSON calls inside each adapter. Do not promote stub endpoint details to
  production without sandbox evidence.
- Implement a **MockGateway** for tests/sandbox.
- Contract tests against mock/provider-sandbox rails.

**Exit criteria:** Registry shows MTN and at least one aggregator enabled with
capabilities; router picks MTN or the aggregator by policy; a simulated callback
flows through the normalizer. No core change needed to add the next rail.

---

## 8. Phase 3 — Inflow & Webhooks

**Goal:** End-to-end collection: merchant creates a payment, customer pays via
MTN, wallet is credited, event fired.

**Status:** implemented in the repo — `PaymentService` (idempotent
create-then-route inflow with request-hash replay/conflict handling; success
posting credits pending — or available when the settlement due instant is
already reached — with `rail_float`/`customer_wallet`/`fee_income` ledger
lines, gateway `fee_bps` fee, `settlement_due_at` from the most-specific
`settlement_policy` (interval/daily-cutoff/cron evaluator), and a
transactional-outbox `payment.succeeded` event), `PaymentCtrl`
(POST/GET/list), signature-verified `WebhookCtrl` at `POST /webhooks/{gateway}`
(duplicate-safe via row-locked status transitions; MTN correlation falls back
from reference-id to `externalId`=idempotency key), hourly pending-expiry
sweep (30 min TTL, late success can still credit), migration 004 (outbox +
payment columns + default 2h policy seed), and unit tests for fee/settlement
math against independently computed vectors. Event emission is the outbox
table (drained to merchant webhooks/notifications in Phase 7); the event
bus is therefore stubbed as designed. Validation: migration 001→004
up/down cycle on real PostgreSQL incl. dedupe-key and FK behaviour. **Not
yet validated:** C++ compile (CI gate, no toolchain here) and live-rail
sandbox flows (MTN/Hubtel webhooks fail closed until a callback secret is
configured — Phase 6 ingress hardening adds IP allowlisting + status
recheck workers).

**Tasks**
- `PaymentCtrl` POST/GET (FR-4.1–4.3); idempotency key.
- Webhook ingress `WebhookCtrl`/`POST /webhooks/{gateway}` (FR-1.10, FR-10.2):
  verify signature → canonical event → enqueue.
- On success: stamp `settlement_due_at` from the merchant/rail settlement policy,
  credit the pending balance, post ledger + fee (FR-4.3, 1.8, 7.4), and emit
  `payment.succeeded`. Actual pending→available release happens in the Phase 6
  settlement batch (or immediately only if the policy is T+0).
- Duplicate/late callback dedup (FR-4.5); expiry handling (FR-4.4).
- Event bus → notification + merchant webhook (stub for now).

**Exit criteria:** Full inflow with MTN + mock; duplicate webhook safely ignored;
balance correct; event emitted.

---

## 9. Phase 4 — Payouts, Internal Transfers & Beneficiaries

**Goal:** Money leaves to banks/wallets and between merchants, safely and reversibly.

**Tasks**
- Beneficiary model + validation (account/wallet format, name match) (FR-5.2).
- `PayoutCtrl` single + bulk (FR-5.1, 5.7); limit/float checks (FR-5.3); fee shown (FR-5.4).
- Async worker: enqueue → adapter `initiatePayout` → poll/webhook → success/reverse (FR-5.5–5.6).
- `TransferCtrl` internal B2B atomic double-entry + optional platform fee (FR-6).
- `float_account` (rail operating float) kept distinct from the safeguarded customer pool; low-float alerts (FR-3.4, 14.3).
- Reversal ledger entries on failure.

**Exit criteria:** Payout to MTN wallet + bank (mock) succeeds; failure reverses
cleanly; internal transfer is instant and atomic; bulk payout rows tracked.

**Status (2026-12-29): implemented.** `BeneficiaryCtrl`/`BeneficiaryService`
(GH MSISDN + bank-account validation, network derivation, soft-disable),
`PayoutCtrl` single + bulk (`PayoutService`, reserve-debit with
limit/float gates and rail fee), the async payout worker in `main.cc`
(30s tick: dispatch → poll → finalize/reverse with compensating ledger
entries), payout webhook application via `WebhookCtrl` fallback, merchant
limits endpoints (`/v1/merchants/{id}/limits`), rail-float safeguarding
accounts with daily deduped low-float alerts, and internal transfers
extended with optional `feeBps` (`POST /v1/ledger/transfers`; destination
`internal` payouts settle instantly through the same path). Migration 005
validated up/down on PostgreSQL; mock-rail end-to-end payout and live-rail
sandbox runs remain gated on CI/container + provider credentials.

---

## 10. Phase 5 — Merchant Portal

**Status: implemented.** Backend: `DashboardCtrl` (summary aggregate),
`StatementCtrl` (JSON + CSV statement reads), `TeamCtrl` (list/create/update/
TOTP-reset, last-admin and self-demotion guards), `POST /v1/auth/change-password`,
merchant-safe `GET /v1/gateways` view (enabled rails, no fees/limits/secrets),
and an honest 501 `ApiKeyCtrl` stub until the FR-8 key program. Frontend: BFF
catch-all proxy (`/api/v1/*`, cookie→Bearer server-side), QR enrollment with
5-minute countdown, dashboard (balances, 7-day chart, rails, recent txns),
transactions (filters + detail drawer), payouts (saved beneficiaries, confirm
dialog), internal transfers, statements (CSV download), team & roles, settings
& security. (System logs landed in Phase 6 — see §11.) FR-9.11 sandbox is the
`MockGateway` rail, visible in-portal when enabled. Also fixed in this phase: cursor pagination binds broke on empty
cursors (`$n::uuid` param typing) — all five list services now bind
infinity/max-uuid sentinels for the first page.

**Goal:** Merchants self-serve the core product in a UI.

**Tasks (API first, then UI; BusinessDesk design scheme)**

*Design system adoption*
- Build `frontend/` (Nuxt 4 + Vue 3 + TypeScript + Tailwind CSS v4) by adapting
  BusinessDesk's `layers/shared` design system and `layers/modules/auth` pattern;
  do **not** mount its legacy ERP/core-banking feature layers.
- Rebrand via `app/app.config.ts` to MagmaPay tokens (BusinessDesk "Forest"
  defaults): primary `#1B4B42`, primaryDark `#0C352D`, primaryLight `#E8F1ED`,
  sidebar `#0C231C`, accent `#E8A33D`; keep the ink/canvas/line scale
  (`#0F172A`/`#F4F6FA`/`#E5E9F0`) and self-hosted **Sora** font from
  `layers/shared/app/assets/css/main.css`. Fix this as the MagmaPay theme in v1
  (no end-user preset switcher); GHS/`en-GH` formatting via the format composable.
- Reuse the shell + component kit: default layout (264px sidebar + topbar,
  max-width 1400px content, footer), BrandMark, AppSidebar/AppTopbar,
  PageHeader, StatCard, BaseCard/BaseButton, DataTable + Pagination, FormField/
  TextInput/SelectInput/TextareaInput, Badge, Tabs, ModalShell/ConfirmDialog,
  EmptyState, ToastHost, AppIcon (Lucide), ECharts wrappers (bars/donut/line).
  Money figures use tabular numerals throughout.

*Session/BFF + auth screens*
- Nuxt server is the BFF: browser calls same-origin `/api/auth/*`; upstream
  Drogon origin is server-only config (`NUXT_AUTH_API_BASE_URL`, origin not path).
  JWT and TOTP challenge live only in HttpOnly, Secure, SameSite=Strict cookies —
  never local/session storage (only the merchant-code hint is remembered).
  Route guards validate via `GET /v1/auth/me` against current tenant policy.
- Auth layout (split brand panel) + login (Merchant Code + email + password),
  then TOTP step: first enrollment shows a **locally generated** QR code
  (`qrcode`, standard `otpauth://` URI, issuer `MagmaPay`) plus manual base32 key
  and a 6-digit verify field; enrolled users see code entry only — never the
  saved QR/secret. Five-minute countdown; expiry returns to password login.

*Portal screens*
- `StatementCtrl` reads; `ApiKeyCtrl` stub; team/roles + security settings UI
  (FR-9.9, FR-9.10) including TOTP enrollment status.
- Dashboard (FR-9.1): balances, today inflow/outflow, recent txns, rail health —
  StatCards + charts.
- Transactions list/detail with status timeline (FR-9.2) — DataTable + filters.
- Payouts & internal transfer screens (FR-9.3–9.4), with ConfirmDialog for
  money-moving actions.
- Responsive + accessibility pass (mobile sidebar/topbar, focus visibility,
  contrast on brand tokens); sandbox environment with `MockGateway` (FR-9.11).

**Exit criteria:** A merchant scans the enrollment QR, verifies a TOTP code, and
only then receives a session; dashboard, payout, internal transfer and transaction
views work in the BusinessDesk-style shell; an unverified/password-only state
cannot reach any protected page.

---

## 11. Phase 6 — Reconciliation, Settlement & Reporting

**Goal:** Money movements are provably correct vs rails; merchants get statements.

**Status: implemented** (migration `006_phase6_settlement_recon_audit.sql`).
Backend: `SettlementService` (effective-dated policy CRUD + batch engine),
`ReconciliationService` (statement ingest/auto-match/breaks/report),
`ReportingService` (cash-flow, fees, settlement, volume), `AuditService`
(append-only `audit_log`, DB trigger-enforced) + controllers
(`SettlementCtrl`, `ReconciliationCtrl`, `ReportCtrl`, `AuditCtrl`). Scheduler
ticks in `main.cc`: settlement evaluation every 60s, recon matching every 5 min.
Key semantics: inflows carry `transaction.settlement_state`
(`pending` → batch → `released`, or `available` when credited straight away);
batch release is idempotent per item-set (attempt-suffixed
`settle-release:<txn>:in/out` ledger keys — a held set re-evaluates under the
next attempt once the safeguarding pool is fixed); safeguarding gate holds the
whole batch when customer liability (available + pending) exceeds the active
pool for a currency; rail `topup` lines credit the `rail_float` account (no
ledger entry — platform postings have no merchant attribution). Ghana business
calendar skips weekends only (no holiday enumeration in v1). Frontend:
Settlements page (batches, line items, policies), Reconciliation page (breaks,
resolve, platform ingest), System logs page (audit trail, FR-9.7). Deferred:
PDF/Excel export (CSV + JSON only, FR-12.8 partial), scheduled report delivery
(FR-12.7), audit coverage of merchant create/status endpoints (team, password,
policy, batch and recon actions are audited today).

**Tasks**
- `SchedulerPlugin` jobs for provider-cycle reconciliation (FR-7.1) and for
  evaluating settlement policies at their configured times—e.g., every 2 hours.
- Statement ingestion (file/API) + auto-match + break flags (FR-7.2).
- `reconciliation` report + exception resolution UI (FR-7.3, 7.5).
- Settlement-policy admin: schedule type (interval/cron/daily cutoff), hold
  period, cutoff, Africa/Accra timezone/business calendar, effective dating and
  audit (FR-7.4, 7.8).
- Settlement-batch engine: select due cleared pending transactions, create an
  idempotent batch, verify safeguarding/limits, apply fees, then move
  pending→available; held/late items roll forward with reasons (FR-7.7).
  Rail float accounting remains distinct from safeguarded customer funds (FR-7.6).
- Reporting module (FR-12): cash flow, statements, fee/commission, settlement,
  reconciliation; CSV/PDF export (FR-12.8); scheduled delivery (FR-12.7).

**Exit criteria:** A policy set to every 2 hours releases a seeded batch correctly;
a safeguarding break holds its batch; recon flags and resolves a seeded break;
merchant downloads a period statement (PDF/CSV).

---

## 12. Phase 7 — API Keys, Webhooks-out & ERP Integrations

**Goal:** Programmatic, automated, and ERP-connected usage.

**Status: implemented** (migration `007_phase7_apikeys_webhooks_erp.sql`).
Key semantics: API tokens are `<mp_|pk_><live|test>_<lookup>_<secret>` and only
the SHA-256 hash is stored; a 20-scope vocabulary (`read:*`, `write:*`,
`erp:*`, `manage:webhooks`, `*`) is enforced in `RbacFilter` (default-deny for
key actors; JWT actors keep controller role checks), publishable keys are
forced read-only at creation and at the filter, per-key + per-merchant rate
limits run in-process, and create/rotate/revoke require an admin role plus
step-up TOTP when enrolled. Webhook subscriptions fan the `outbox_event` outbox
(dedupe-keyed per subscription/event) into signed deliveries
(`MagmaPay-Signature: t=…,v1=HMAC-SHA256(secret, "t.body")`, secret sealed
AES-256-GCM and shown once) with 15s→2h backoff, dead-letter after 8 attempts
and replay; delivery runs on a 15s tick in `main.cc`. ERP connectors
(`integrations/erp`) map transactions per provider (generic/Odoo/QuickBooks/
Sage) with merchant field-mapping renames, pull sync, endpoint push and
JSON/CSV/GL-journal exports (balanced double-entry lines: bank 101000,
revenue 400000, payouts 500000, fees 710000). Frontend: real API keys page
(create/rotate/revoke with step-up), Webhooks page (subscriptions, ping,
deliveries, replay), ERP page (connections, pull/push, exports). Also fixed: the
shared gateway HTTP client now uses Drogon's URL-form factory — the previous
`(authority, use_ssl)` call bound `use_ssl` to the port parameter, so real
gateway/ERP HTTP calls could never connect (mock adapter unaffected).
Deferred: per-key monthly quota reporting, webhook payload schema versioning,
ERP OAuth/app-token flows beyond `apiKeyRef` secrets plumbing.


**Tasks**
- `ApiKeyCtrl` full lifecycle: create/rotate/revoke, scopes, hashed storage,
  rate limits (FR-8). HMAC-signed key auth in `AuthFilter`.
- Merchant **webhook subscriptions**: register URL, sign events (HMAC),
  retry/backoff, delivery history (FR-10.1–10.4).
- `integrations/erp`: adapter pattern (mirror FR-1) for Odoo/QuickBooks/Sage;
  GL/journal export + field mapping (FR-11).
- Push events to ERP endpoints (FR-11.4).

**Exit criteria:** Dev creates a scoped key, receives signed webhooks with
retry; an ERP connector pulls/syncs transactions via field mapping.

---

## 13. Phase 8 — Compliance, Security Hardening & Observability

**Goal:** Bank-of-Ghana-ready controls and production-grade security.

**Status (2026-12-30): implemented** (migration
`008_phase8_compliance.sql`; `core/compliance/` services +
`ComplianceCtrl`/`ReturnsCtrl`; portal Verification & KYC and Compliance
console pages). KYC lifecycle with tiered documents/limits and transaction
gating (rejected/suspended blocked; unapproved capped at individual-tier
limits); sanctions/PEP screening (token-similarity match ≥85%, PEP→flagged,
sanctions→blocked) on merchant onboarding, activation, payout destinations
and manual runs, raising deduped alerts; configurable monitoring rules
evaluated on a 5-minute tick and on demand; SAR case management with FIU
export; BoG returns from **versioned definitions** (example templates seeded —
real templates/deadlines are licensing inputs loaded as configuration, never
hardcoded) with preparer/checker approval, immutable checksummed snapshots
and an acknowledgement log; immutable audit with PII redaction at write time,
GUC-gated retention scrubbing and data-subject erasure; step-up TOTP on
beneficiary add/change, payouts above the configurable threshold, settlement
policy and role changes, and erasure; operator-assisted TOTP reset that never
reveals the secret and is audited; session-version revocation (password
change, TOTP reset and erasure invalidate outstanding JWTs via the `sv`
claim); secrets externalised via `MAGMAPAY_TOTP_KEY` / `MAGMAPAY_JWT_SECRET`
environment overrides (fail-closed when absent); platform ops summary with
queue counts and SLO breach flags. Unit tests 58 cases / 384 assertions;
full smoke (Phases 0–8) 172 checks green, ASan clean.

**Tasks**
- KYC lifecycle + tiers + document verification integration (FR-2.2–2.4, FR-16.1).
- Sanctions/PEP screening hook on merchants & high-risk payouts (FR-16.2).
- Transaction monitoring rules → alerts/cases (FR-16.3).
- SAR/STR case management + FIU reporting export (FR-16.4).
- **BoG regulatory returns:** obtain prescribed templates/deadlines, then encode
  versioned return definitions (format + cadence/due rule + field mappings),
  preparer/checker approval, immutable snapshots/checksums, and a submission
  acknowledgement log (FR-16.5). Exact templates/deadlines are licensing inputs,
  not hardcoded assumptions.
- Immutable `audit_log`; PII redaction; retention policy (FR-13, NFR-9, 16.7).
- Security: secrets in vault, encryption at rest, PCI scoping, pen-test
  checklist (§12).
- **TOTP hardening:** step-up TOTP re-verification for sensitive actions (API-key
  create/rotate, beneficiary add/change, payouts above threshold, settlement-
  policy and role changes); operator-assisted lost-device recovery runbook
  (verify identity → audited credential deletion + invalidate all challenges in
  one transaction → re-enroll at next login; never reveal the saved secret);
  decide/track session-version or denylist revocation (password change/reset does
  not revoke existing JWTs in the BusinessDesk model).
- Observability: dashboards, SLO alerts, tracing (§13).

**Exit criteria:** KYC gating enforced; a suspicious-velocity case is raised and
exported; a BoG return generates from a versioned definition with approval
evidence; audit log immutable; secrets externalized incl. the separate TOTP key (fail
closed when absent); dashboards live; step-up TOTP enforced on sensitive
actions; lost-device recovery operator-assisted and audited.

---

## 14. Phase 9 — Launch, Scale & DR

**Goal:** Production readiness and resilience.

**Tasks**
- Horizontal scaling validation; DB read replicas; worker scaling.
- Load tests vs NFR-2/3 (k6/wrk); tune.
- **Shared-DB optimisation pass:** PgBouncer/pool tuning, index and partition
  maintenance, slow-query review (`pg_stat_statements`), materialised rollups and
  archive policy; shard only on measured need (Spec §8.1).
- Backups PITR + tested restore (NFR-16); DR runbook.
- Onboarding/validation of additional rails (aggregators after sandbox proof;
  Vodafone, AirtelTigo, GIP, card PSP) via adapter pattern — no core changes
  (FR-1.4).
- **2FA deployment proof:** phone-scan enrollment against the deployed stack,
  multi-replica challenge/replay race checks, clock-skew (±1 step) verification,
  and confirmation that secrets/codes/challenges never appear in logs.
- Go-live checklist: licensing confirmation, monitoring, incident response.

**Exit criteria:** Sustains target TPS; restore drill passes; ≥3 live rails
configured; go-live sign-off.

**Implemented (migration `009_phase9_scale_ops.sql`):** maintenance tick
(partition ensure ×2, rollup refresh, batched pruning — `core/ops/`,
`POST /v1/admin/ops/maintenance/run`) with hybrid rollup+live reporting
reads; `audit_log` rebuilt as monthly-partitioned (36 pre-created) with
immutability trigger preserved; PgBouncer/pool tuning (50 conns ≈ 5 API
instances × 10); WAL archiving in compose + `scripts/backup.sh` /
`scripts/restore.sh` (drill passed 2026-12-30); `scripts/loadtest.py`
(in-journey initiate p95 36.8 ms, ~512 TPS/class single-node — NFR-2/3
met with headroom); fail-closed Vodafone/AirtelTigo/GIPSS/card sandbox
adapters (`test/phase9_test.cc`); smoke §16 proves two-instance
idempotency, TOTP race/replay/±1-skew and log secrecy; runbook +
go-live checklist in `docs/OPERATIONS.md`.

---

## 14a. Post-Phase-9 backlog — remaining work to full implementation

**Status (2026-12-30):** Phases 0–9 are code-complete and verified (unit
60/424, smoke 197/197, ASan clean, CI green). The items below are what
separates the current build from full SPEC coverage and production
go-live. They are tracked here rather than silently open.

**A. Live rail enablement (FR-1.4 / FR-1.11)**
- Vodafone, AirtelTigo, GIPSS and card PSP adapters are fail-closed
  stubs (`gateway_not_configured`) by design until provider API
  specs/credentials exist — implement against the normalized contract,
  sandbox-prove, then enable (no core changes).
- MTN/Paystack/Flutterwave/Hubtel adapters are real HTTP
  implementations but sandbox validation with real test keys is still
  pending (FR-1.11); gateway rows remain `enabled=false` until
  credentials are supplied. Phase 9 exit criterion "≥3 live rails" is
  met only in mock/demo terms until then.

**B. Deferred SPEC functional items**
- FR-14 notifications: webhook channel (Phase 7) and in-app monitoring
  alerts (Phase 8) exist; email/SMS provider delivery with templates
  and per-merchant subscriptions is not implemented.
- FR-12.7 scheduled report generation/delivery; FR-12.8 PDF/Excel
  export (CSV/JSON done — FR-12.8 partial).
- Per-key monthly quota reporting; webhook payload schema versioning.
- ERP OAuth/app-token flows beyond `apiKeyRef` secret plumbing.
- Audit coverage of merchant create/status endpoints (team, password,
  policy, batch and recon actions are audited today).

**C. Platform wiring**
- Read replicas: topology/runbook documented in
  `docs/OPERATIONS.md` §1, but the app has a single primary pool — no
  replica read-routing in code/config yet.

**D. External & go-live inputs (SPEC §16 open questions; OPERATIONS §8)**
- Bank of Ghana EPSP licence confirmation; prescribed return
  templates, formats, cadences and validation rules (system supports
  versioned definitions — templates are licensing inputs).
- Safeguarding bank/account legal structure and liquidity evidence.
- Production/sandbox specs and credentials for Vodafone Cash,
  AirtelTigo Money, Paystack/Flutterwave Ghana and Hubtel.
- Go-live checklist execution: production monitoring/alerts wiring,
  scheduled backups + off-site copies, load re-run on production
  hardware, incident-response rota, formal sign-off.

**E. Out of scope for v1 by design (SPEC §2.2 — not gaps)**
- Lending, FX trading, crypto, investment products; white-label
  reseller console; consumer P2P app; multi-currency (later phase).

---

## 15. Database Schema & Migrations

Logical tables (extend `models/model.json`): `merchant`, `merchant_user`,
`api_key`, `wallet`, `ledger_entry`, `transaction`, `payout`, `transfer`,
`gateway`, `gateway_event`, `reconciliation`, `float_account`,
`settlement_policy`, `settlement_batch`, `safeguarding_account`, `kyc_record`,
`compliance_case`, `regulatory_return_definition`, `regulatory_submission`,
`webhook_subscription`, `webhook_delivery`, `audit_log`, `notification`,
`erp_integration`, `user_totp_credential`, `user_totp_challenge`,
`user_totp_rate_limit` (see §8 of spec).

**Conventions — one shared, optimised database**
- **One logical PostgreSQL DB for every merchant.** No database or schema per
  customer. All merchant-owned rows carry `merchant_id NOT NULL`; repositories
  always predicate on it; composite FKs/uniqueness provide defence in depth.
- All money as integer minor units (pesewas) to avoid float errors.
- `ledger_entry` append-only; corrections are new reversing entries.
- TOTP secrets: AES-256-GCM ciphertext only (AAD = subject+merchant), separate
  `TOTP_KEY` from Vault/KMS; challenges store SHA-256 token hashes only; expired
  challenges/rate windows purged by the scheduler job.
- PgBouncer (transaction pooling) in front of PostgreSQL; bounded pools per
  service; prepared statements where pooling mode/configuration safely supports them.
- Targeted indexes: unique `(merchant_id, idempotency_key)` and
  `(gateway_id, external_ref)`; `(merchant_id, status, settlement_due_at)` for
  settlement selection; covering indexes for statements; partial indexes for
  pending/processing/unmatched work.
- Monthly range partitioning by `created_at` for append-only high-volume tables
  (`ledger_entry`, `transaction`, `gateway_event`, `audit_log`); queries bounded
  by tenant/time for partition pruning; archive closed partitions per retention.
- Keyset/cursor pagination (not deep `OFFSET`) for merchant/API lists.
- Redis for idempotency/rate limits/short-lived aggregates only — the DB ledger
  stays authoritative. Read replicas and hourly/daily rollups serve portal,
  reporting, and statement generation.
- `pg_stat_statements` + slow-query logs reviewed in performance tests; no
  unbounded exports/`SELECT *` on hot paths.
- Migrations versioned in `migrations/`; applied via CI with rollback scripts.

---

## 16. Risks & Mitigations

| Risk | Impact | Mitigation |
|------|--------|------------|
| Rail API instability / changing specs | Outages, reconciliation breaks | Adapter isolation; circuit breakers; contract tests; graceful degradation |
| Licensing delay (BoG) | Cannot go live | Engage legal early; operate via licensed partner if needed |
| Ledger bugs → money loss | Critical | Double-entry invariants + extensive unit tests; reconciliation safety net |
| Duplicate webhooks/postings | Over/under-crediting | Idempotency keys + dedup by external_ref |
| PII / compliance breach | Legal, fines | Vault secrets, encryption, audit, DPC alignment from Phase 0/8 |
| Float shortfall on payouts | Failed payouts | Float monitoring + alerts + auto-replenish rules |
| Safeguarding shortfall (EPSP) | Customer funds at risk; licence breach | Segregated accounts; liability reconciliation every settlement cycle; hold releases on breaks; alerts/audits |
| Noisy tenant saturates shared DB | Portal/API degradation for all merchants | PgBouncer/bounded pools, rate limits, targeted indexes/partitioning, read replicas/rollups, slow-query governance |
| Settlement-policy misconfiguration | Early/late release, merchant disputes | Maker-checker + effective dating, dry-run preview, audit trail, idempotent batches |
| BoG return template/cadence changes | Late or non-compliant regulatory filing | Versioned return definitions, due-date alerts, preparer/checker approval, retained snapshots/acknowledgements |
| TOTP key loss / wrong rotation | All authenticators unusable | Separate backed-up `TOTP_KEY` in Vault/KMS, same on all replicas, fail closed; rotation only via re-encryption migration |
| Lost authenticator device | User lockout | Operator-assisted, audited recovery (invalidate challenges + delete credential, re-enroll); no secret reveal |
| Clock skew beyond ±1 step | Valid codes rejected | NTP sync on all replicas; monitor verify failures |
| Design drift from BusinessDesk scheme | Inconsistent portal UX | Pin tokens/components in `app.config.ts` + shared layer; visual/typecheck CI |
| C++ talent / velocity | Schedule | Strong testing, clear module boundaries, codegen via Drogon |
| Scope creep (consumer P2P, FX) | Slip | Keep v1 scope (§2.2); defer explicitly |

---

## 17. Definition of Done & Milestones

**Per-phase DoD**
- Builds in CI; unit + integration tests green; migrations applied; manual
  smoke in sandbox; docs updated; demo to product.

**Milestones**
- **M0 (Phase 0–1):** TOTP auth + ledger working → "money moves correctly, access is verified".
- **M1 (Phase 2–3):** First live collection rail (MTN) end-to-end.
- **M2 (Phase 4–5):** Payouts + BusinessDesk-scheme portal usable by a pilot merchant.
- **M3 (Phase 6–7):** Reconciliation + API/ERP automation.
- **M4 (Phase 8–9):** EPSP safeguarding and BoG returns ready; configurable settlement proven; multi-rail production launch.

**Suggested sequencing note:** Phases are mostly sequential, but the frontend
design-system scaffold (Phase 0, BusinessDesk layers) can proceed in parallel,
and Phases 5 (UI) and 7 (ERP) can parallelize once the API (Phases 1–4) is stable. Always keep the
**ledger + idempotency** rock-solid before scaling rails.

---

### How to use these docs
- Start with **Phase 0** and **Phase 1** (foundation + ledger) — everything
  depends on a correct ledger.
- Treat EPSP safeguarding, configurable settlement, and shared-DB tenancy as
  Phase 0/1 foundations — not launch-time add-ons.
- Add rails incrementally via the adapter pattern; never block core on a single
  operator's API.
- Build the portal from BusinessDesk's shared design layer + TOTP auth model;
  rebrand tokens/issuer to MagmaPay, never mount its legacy ERP layers.
- Keep `SPECIFICATION.md` as the requirements oracle; map every PR to a
  requirement ID (e.g., `FR-4.3`) for traceability.
