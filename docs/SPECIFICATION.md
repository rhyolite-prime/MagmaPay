# MagmaPay — Platform Specification

> **MagmaPay** is a multi-gateway payment orchestration platform with a merchant
> portal. It connects to multiple underlying payment rails (mobile money, banks,
> cards, and other merchants on the same platform) purely through **configuration**,
> and gives onboarded merchants a single place to track cash inflow/outflow, move
> money to banks / mobile-money wallets / other businesses, manage API keys, read
> system logs, produce financial reports & statements, and integrate with ERPs.
>
> **Target market:** Ghana / West Africa.
> **Tech baseline:** C++ + Drogon (HTTP framework), PostgreSQL (system of record),
> Redis (cache / idempotency / pub-sub), async workers. This document is
> stack-aware but written so the requirements are testable regardless of language.
>
> **Confirmed product decisions:** MagmaPay **holds customer funds** and operates
> as an EPSP wallet platform; settlement schedules are **configurable** (for
> example, release cleared funds every 2 hours); and all merchants share **one
> logical PostgreSQL database** with row-level tenancy and database optimisation
>> techniques (see NFR-19 and §8.1). The merchant portal frontend follows the
> **BusinessDesk design scheme** (Nuxt 4/Vue 3/Tailwind v4 shared layer, FR-9.12),
> and human login uses **TOTP two-factor authentication** modelled on
> BusinessDesk's tenant TOTP implementation (§12.1.1).

---

## Table of Contents

1. [Product Overview](#1-product-overview)
2. [Scope](#2-scope)
3. [Glossary](#3-glossary)
4. [Actors & Personas](#4-actors--personas)
5. [Functional Requirements](#5-functional-requirements)
6. [Non-Functional Requirements](#6-non-functional-requirements)
7. [Gateway Adapter Architecture](#7-gateway-adapter-architecture)
8. [Domain Model](#8-domain-model)
9. [API Surface](#9-api-surface)
10. [Core Transaction Flows](#10-core-transaction-flows)
11. [Integrations](#11-integrations)
12. [Security & Compliance](#12-security--compliance)
13. [Observability](#13-observability)
14. [Testing Strategy](#14-testing-strategy)
15. [Deployment & Infrastructure](#15-deployment--infrastructure)
16. [Assumptions & Open Questions](#16-assumptions--open-questions)

---

## 1. Product Overview

### 1.1 Vision
A merchant should integrate **once** with MagmaPay and instantly reach every
relevant payment rail in Ghana — MTN MoMo, Vodafone Cash, AirtelTigo Money,
bank accounts via GhIPSS (GIP / gh-link / e-zwich), and card acquirers — without
rewriting code each time a rail changes or a new one is added. Adding a gateway
is a **configuration + adapter** exercise, not a product rewrite.

### 1.2 Problems solved
- **Fragmentation:** Each mobile-money operator and bank has its own API, auth,
  and settlement cycle. Merchants avoid N separate integrations.
- **Visibility:** One ledger, one dashboard, one statement across all rails.
- **Payouts:** Send to any bank or wallet from a single interface / API.
- **B2B on-platform:** Transfers between two merchants on MagmaPay settle
  instantly and cheaply via the internal ledger (no external rail needed).
- **Compliance:** Centralized KYC/AML, audit trail, and regulator reporting.
- **ERP continuity:** Expose data to accounting/ERP systems via API + standard exports.

### 1.3 Platform layers
| Layer | Responsibility |
|-------|----------------|
| **Connectivity / Adapter layer** | One normalized interface per gateway rail, configured declaratively |
| **Ledger / Core** | Double-entry accounting, balances, float, idempotency, reconciliation |
| **Orchestration** | Smart routing, failover, fee calculation, retry |
| **Product / Merchant layer** | Portal, API, webhooks, API-key management |
| **Platform Ops** | Tenancy, onboarding, compliance, ops tooling |

---

## 2. Scope

### 2.1 In scope
- Multi-gateway connectivity via configuration (mobile money, banks, cards, on-platform B2B).
- Merchant onboarding, KYC, risk tiering.
- Unified ledger (inflow, outflow, internal transfer, refund, chargeback).
- Merchant portal: dashboard, transactions, payouts, API keys, logs, reports, statements.
- REST API + webhooks for programmatic access.
- Reconciliation & settlement with each gateway.
- ERP / accounting integrations (generic + configurable).
- Compliance: AML/KYC, sanctions screening, audit trail, regulator reporting hooks.

### 2.2 Out of scope (v1)
- Becoming a licensed bank / deposit-taking institution. MagmaPay **holds
  customer funds** (stored-value / e-wallet model) and therefore operates as an
  **Enhanced Payment Service Provider (EPSP)** under the Payment Systems and
  Services Act, 2002 (Act 987) — licensing handled separately, see §12.
- Lending, FX trading, crypto, investment products.
- White-label reseller console (later phase).
- Consumer P2P app (on-platform B2B only for v1; consumer optional later).

---

## 3. Glossary

| Term | Meaning |
|------|---------|
| **Rail / Gateway** | An underlying payment method or provider (e.g., MTN MoMo, GIP). |
| **Adapter / Connector** | Code that maps MagmaPay's normalized API to a specific rail. |
| **Merchant** | A business onboarded to MagmaPay with a wallet/account. |
| **Wallet / Account** | A merchant's balance holder in the internal ledger. |
| **Float** | Pre-funded balance held with a rail operator to enable payouts. |
| **Inflow / Collection** | Money received by a merchant (customer pays). |
| **Outflow / Payout / Disbursement** | Money sent out by a merchant (to bank/wallet/another business). |
| **Settlement** | Movement of cleared funds between MagmaPay and a rail/merchant. |
| **Settlement policy** | Configurable rule for when cleared funds become available (e.g., every 2 hours, daily cutoff, T+1). |
| **Settlement batch** | Idempotent group of transactions released together under a settlement policy. |
| **Reconciliation** | Matching MagmaPay records to rail statements. |
| **Idempotency** | Guarantee a request is processed at most once. |
| **GL** | General Ledger (double-entry). |
| **PSP / PSA / EPSP** | Payment Service Provider / Aggregator / Enhanced PSP (BoG license types). MagmaPay is an **EPSP**. |
| **Stored-value / e-wallet** | Customer funds are held as balances in MagmaPay wallets (not passed straight through). |
| **TOTP** | Time-based one-time password (RFC 6238) from an authenticator app; the second factor after the portal password. |
| **BFF** | Backend-for-frontend (Nuxt server) proxying browser `/api/*` calls to Drogon and holding JWT/TOTP challenge in HttpOnly cookies. |
| **Safeguarding** | Customer funds are segregated from MagmaPay's operating funds, per EPSP rules. |
| **Nostro / pool account** | Bank account(s) where safeguarded customer funds are held; reconciled daily against total customer liabilities. |
| **GhIPSS** | Ghana Interbank Payment and Settlement Systems (operator of GIP, gh-link, e-zwich, MMI). |
| **MMI** | Mobile Money Interoperability (person-to-person across operators). |
| **FIU** | Financial Intelligence Centre (Ghana AML unit). |
| **Regulatory return** | A prescribed report filed with BoG. Its **format** is the required template/structure; its **cadence** is how often it is due (see §12.4). |
| **DPC** | Data Protection Commission (Ghana). |

---

## 4. Actors & Personas

| Actor | Description | Key needs |
|-------|-------------|-----------|
| **End Customer** | Pays a merchant via MoMo/bank/card. | Smooth checkout, confirmation, refunds. |
| **Merchant Admin** | Owns the merchant account. | Dashboard, payouts, API keys, statements, users. |
| **Merchant Staff** | Operates the portal on behalf of admin. | Role-scoped access, read/operate only. |
| **Merchant Developer** | Integrates the API. | Clear API, webhooks, sandbox, keys. |
| **Merchant Finance** | Reconciles books. | Statements, exports, reports. |
| **Compliance Officer (MagmaPay)** | AML/KYC, reporting. | Case management, SAR/STR filing, audit. |
| **Platform Operator / Ops** | Runs the platform. | Gateway config, monitoring, incident response. |
| **Super Admin** | Full access. | Tenant mgmt, config, overrides. |
| **Auditor / Regulator** | BoG / FIU / DPC. | Read-only evidence, reports. |

---

## 5. Functional Requirements

Requirements are grouped by module and numbered for traceability (e.g., `FR-2.3`).

### FR-1. Multi-Gateway Connectivity (core differentiator)

- **FR-1.1** A **Gateway Registry** stores every rail as a configuration record
  (type, endpoint, credentials-reference, capabilities, status, fee schedule,
  currency, limits, supported directions).
- **FR-1.2** Each gateway is implemented as an **Adapter** exposing a single
  normalized contract: `initiateInflow`, `initiatePayout`, `checkStatus`,
  `reconcile`, `handleWebhook`. Adding a rail = new adapter + config row, **no
  core changes**.
- **FR-1.3** Adapters are selected/configured **declaratively** (YAML/JSON +
  DB overrides) — credentials live in a secret store, never in source.
- **FR-1.4** The platform supports, at minimum, these rail families:
  - Mobile Money: **MTN MoMo**, **Vodafone Cash**, **AirtelTigo Money**.
  - PSP aggregators: **Paystack**, **Flutterwave**, **Hubtel** (adapter stubs in
    `gateways/paystack/`, `gateways/flutterwave/`, `gateways/hubtel/`).
  - Bank: **GhIPSS GIP** (instant pay), **gh-link**, direct bank APIs, **e-zwich**.
  - Card: Visa/Mastercard via an acquiring PSP.
  - On-platform: internal ledger B2B transfer.
- **FR-1.5** **Routing & failover:** rules decide which adapter(s) to use per
  transaction (cost, success rate, merchant preference, rail health). Automatic
  fallback on failure.
- **FR-1.6** **Capability detection:** core queries a gateway's declared
  capabilities (e.g., "payout-to-wallet", "refund-supported") before offering it.
- **FR-1.7** **Status & health:** per-gateway liveness, latency, success-rate
  metrics; auto-disable unhealthy rails.
- **FR-1.8** **Fee schedule:** per-gateway, per-direction, per-tier fees computed
  and posted to the ledger automatically.
- **FR-1.9** **Normalization:** all gateways emit a common transaction/status
  model so downstream code is rail-agnostic.
- **FR-1.10** **Webhook ingestion:** a generic, signed webhook receiver routes
  rail callbacks to the correct adapter for verification.
- **FR-1.11** **Aggregator adapter stubs:** Paystack, Flutterwave, and Hubtel are
  represented by stub adapters documenting representative endpoints, auth,
  request fields, status mapping, and webhook-signature checks. Their HTTP calls
  and provider-message parsing must be completed and validated against provider
  sandbox documentation/credentials in Phase 2; production must never rely on
  guessed endpoint details.

### FR-2. Merchant Onboarding & KYC

- **FR-2.1** Self-serve or operator-assisted merchant signup with business details.
- **FR-2.2** **KYC tiers** (individual, sole proprietor, registered company) with
  required documents per tier.
- **FR-2.3** Document upload + verification status (pending/approved/rejected);
  integration with a KYC provider (e.g., verification API) optional but the
  lifecycle must exist.
- **FR-2.4** **Risk tiering** sets default transaction/balance limits.
- **FR-2.5** Approval workflow (draft → submitted → under review → active/suspended).
- **FR-2.6** Suspension / termination with reason codes and balance handling.
- **FR-2.7** Per-merchant configuration: enabled rails, default currency (GHS),
  settlement policy (interval/calendar schedule, cutoff, hold period), and
  notification preferences.
- **FR-2.8** **Safeguarding arrangement:** customer funds are held in segregated
  bank/pool accounts, independent of MagmaPay operating accounts. Merchant wallet
  balances are liabilities backed by those safeguarded assets.

### FR-3. Wallet / Ledger & Balances

- **FR-3.1** Double-entry **general ledger**; every balance movement is a posted
  journal entry (debit/credit, immutable).
- **FR-3.2** Each merchant has at least one **wallet** (default GHS); multi-currency
  later.
- **FR-3.3** Real-time **available** vs **pending** balance (pending = in-flight/
  uncleared).
- **FR-3.4** **Float accounts** per rail to fund payouts; float replenishment &
  low-balance alerts.
- **FR-3.5** Idempotent balance operations; no negative balance unless explicitly
  permitted by limit config.
- **FR-3.6** Full transaction history queryable by merchant, date, type, status,
  rail, reference.
- **FR-3.7** Soft-delete / immutable audit: ledger entries never update in place;
  corrections are reversing entries.
- **FR-3.8** **Customer-funds and liability accounts:** the chart of accounts must
  include customer liabilities, safeguarded bank/pool assets, rail float/nostro
  accounts, fee income, and suspense/clearing accounts.
- **FR-3.9** **Safeguarding reconciliation:** total customer liabilities must
  reconcile to safeguarded assets at every settlement cycle and at least daily.
  A shortfall or break places affected settlements/payouts on hold and raises an
  operations/compliance alert.

### FR-4. Inflow / Collections

- **FR-4.1** Create a **payment request** (amount, currency, rail preference,
  customer reference, callback/redirect).
- **FR-4.2** Generate rail-specific instruction (e.g., MoMo push, bank transfer
  details, checkout redirect).
- **FR-4.3** Poll or receive webhook; on success, credit merchant wallet (pending →
  available per settlement rules).
- **FR-4.4** Handle partial payment, timeout/expiry, and customer cancellation.
- **FR-4.5** Idempotent against duplicate rail callbacks (same external reference).
- **FR-4.6** Customer-facing confirmation (SMS/push optional via notification module).

### FR-5. Outflow / Payouts / Disbursements

- **FR-5.1** Payout to **bank account**, **mobile-money wallet**, or **another
  MagmaPay merchant** (internal).
- **FR-5.2** Validate beneficiary (account/wallet format, name match where
  available) before dispatch.
- **FR-5.3** Respect merchant & rail **limits** and **balance/float** checks.
- **FR-5.4** Fee calculation and deduction visible pre-confirmation.
- **FR-5.5** Async processing with status tracking (queued → processing → success/
  failed → reversed on failure).
- **FR-5.6** Automatic reversal & ledger correction on gateway failure/timeout.
- **FR-5.7** Bulk payouts (file upload / API batch) with per-row status.

### FR-6. Internal Transfers (B2B on same gateway)

- **FR-6.1** Transfer between two MagmaPay merchants instantly via ledger (no
  external rail).
- **FR-6.2** Optional fee (platform commission) posted to platform revenue
  account.
- **FR-6.3** Both parties get immutable transaction records + notifications.
- **FR-6.4** Respects per-merchant limits and KYC status of sender & receiver.

### FR-7. Reconciliation & Settlement

- **FR-7.1** Per-gateway **statement ingestion** (file/API) on a schedule,
  including intraday cycles where the provider supports them.
- **FR-7.2** Auto-match MagmaPay transactions to rail records by reference/amount/
  timestamp; flag **unmatched / mismatched**.
- **FR-7.3** Generate **reconciliation reports** per gateway and period.
- **FR-7.4** **Configurable settlement:** each merchant and/or rail has a
  settlement policy defining schedule type (rolling interval, fixed times/cron,
  daily cutoff, or T+0/T+1/T+2), hold/clearing period, business-day calendar,
  cutoff, and timezone. Examples: every 30 minutes, **every 2 hours**, 16:00
  daily, or next business day. Schedules are data/configuration, never hardcoded
  in application logic.
- **FR-7.5** Exception workflow for manual resolution of breaks.
- **FR-7.6** Float top-up accounting when a rail settles to MagmaPay's
  nostro/pool accounts.
- **FR-7.7** **Settlement batches:** the scheduler selects cleared pending
  transactions whose `settlement_due_at` is due, creates an idempotent batch
  (merchant + policy + window), applies fees, verifies safeguarding and limits,
  then moves pending → available. Late, held, or failed items roll to a later
  eligible batch with a recorded reason; they are never silently dropped.
- **FR-7.8** Settlement-policy changes are effective-dated and audited. Changing
  a policy must not rewrite already-released batches.

### FR-8. API Keys & Access Management

- **FR-8.1** Merchants create/rotate **API keys** (publishable vs secret), scoped
  to environments (live/sandbox).
- **FR-8.2** Keys are hashed at rest; only prefix shown after creation.
- **FR-8.3** Per-key **scopes/permissions** (e.g., `read:transactions`,
  `write:payouts`).
- **FR-8.4** Revoke / expire keys; last-4 visibility; usage logs.
- **FR-8.5** Rate limiting per key/merchant; quota enforcement.

### FR-9. Merchant Portal

- **FR-9.1** **Dashboard:** available/pending balance, today's inflow/outflow,
  recent transactions, rail health, pending actions.
- **FR-9.2** **Transactions:** filterable/searchable list + detail (rail, fees,
  status timeline, references).
- **FR-9.3** **Payouts:** initiate single/bulk, beneficiary book, schedule.
- **FR-9.4** **Internal transfer** UI.
- **FR-9.5** **API keys** management UI (FR-8).
- **FR-9.6** **Statements & Reports:** generate by period; export CSV/PDF;
  summary + line items.
- **FR-9.7** **System logs:** merchant-scoped activity & API call logs (read-only).
- **FR-9.8** **Webhook subscriptions:** register endpoints, see delivery history.
- **FR-9.9** **Team & roles:** invite staff, assign roles, audit member actions.
- **FR-9.10** **Settings:** profile, KYC status, enabled rails, notifications.
- **FR-9.11** **Sandbox:** isolated test environment with simulated rails.
- **FR-9.12** **Design system (BusinessDesk scheme):** the portal is a Nuxt 4 +
  Vue 3 + TypeScript + Tailwind CSS v4 app adapted from BusinessDesk's shared
  design-system layer (not its legacy ERP feature layers), rebranded to MagmaPay
  via config tokens — deep-green primary/sidebar, amber accent, ink/canvas/line
  neutrals, self-hosted Sora type — with the BusinessDesk shell (sidebar + topbar)
  and shared components (stat cards, data tables, forms, badges, modals, toasts,
  charts). Responsive and accessible; money shown with tabular numerals and
  `en-GH`/GHS formatting.
- **FR-9.13** **Secure auth experience:** split-panel login (Merchant Code + email
  + password) followed by the TOTP step (§12.1.1) — first-time enrollment shows a
  locally generated QR code and manual key, enrolled users only enter a 6-digit
  code. Session via same-origin BFF with HttpOnly cookies; no JWT/challenge in
  browser storage.

### FR-10. Webhooks & Events

- **FR-10.1** Emit signed events: `payment.succeeded`, `payment.failed`,
  `payout.succeeded`, `payout.failed`, `transfer.completed`, `kyc.updated`, etc.
- **FR-10.2** At-least-once delivery with retry/backoff; merchant can replay.
- **FR-10.3** Signature verification (HMAC) documented for merchants.
- **FR-10.4** Delivery history + failure alerting.

### FR-11. ERP / Third-party Integrations

- **FR-11.1** Generic **REST export** of transactions/statements for ERPs.
- **FR-11.2** Standard formats: **CSV**, **JSON**, and accounting-friendly
  **GL/Journal export**.
- **FR-11.3** Pre-built connectors (configurable): common ERPs (e.g., Odoo,
  QuickBooks, Sage, MS Dynamics) via adapter pattern mirroring FR-1.
- **FR-11.4** Webhook-driven sync (push events to ERP endpoint).
- **FR-11.5** Field-mapping configuration so merchant maps MagmaPay fields → ERP fields.

### FR-12. Reporting & Statements

- **FR-12.1** **Cash flow statement:** inflow vs outflow over a period by rail.
- **FR-12.2** **Transaction statements:** per-merchant periodic statements
  (opening/closing balance, movements).
- **FR-12.3** **Fee & commission report:** platform revenue, rail fees.
- **FR-12.4** **Settlement report:** per rail, per cycle.
- **FR-12.5** **Reconciliation report** (FR-7.3).
- **FR-12.6** **Compliance reports:** volume by merchant, SAR/STR inputs,
  threshold monitoring, and data extracts for BoG regulatory returns (FR-16.5).
- **FR-12.7** Scheduled report generation + delivery (email/ERP).
- **FR-12.8** Export to PDF/CSV/Excel.

### FR-13. System Logs & Audit Trail

- **FR-13.1** Immutable **audit log** of all state-changing actions (who/what/when/
  before/after).
- **FR-13.2** API access logs: key, endpoint, status, latency, IP.
- **FR-13.3** Gateway interaction logs: request/response (PII-redacted), latency,
  status.
- **FR-13.4** Merchant-visible vs platform-only log separation.
- **FR-13.5** Search/retention per compliance policy (see §12).

### FR-14. Notifications

- **FR-14.1** Channels: email, SMS, in-app, webhook.
- **FR-14.2** Event-driven templates; per-merchant subscription control.
- **FR-14.3** Critical alerts: low float, reconciliation breaks, rail down, fraud flags.

### FR-15. Platform Ops / Admin

- **FR-15.1** Gateway registry CRUD + enable/disable + config validation.
- **FR-15.2** Merchant lifecycle management & overrides.
- **FR-15.3** Global monitoring dashboards (throughput, success rate, rails).
- **FR-15.4** Manual reconciliation & exception resolution tooling.
- **FR-15.5** Configuration of fees, limits, routing rules.
- **FR-15.6** Incident response console.

### FR-16. Compliance (Ghana)

- **FR-16.1** **KYC/AML** lifecycle (FR-2) with risk-based tiers.
- **FR-16.2** **Sanctions / PEP screening** on merchants & high-risk payouts.
- **FR-16.3** **Transaction monitoring** rules for suspicious activity (structuring,
  velocity, thresholds) → alerts/cases.
- **FR-16.4** **SAR/STR** case management and reporting hooks to **FIU**.
- **FR-16.5** **BoG regulatory returns:** produce each required return in its
  prescribed **format** (template/fields/file or API structure) by its prescribed
  **cadence** (frequency and deadline). Return definitions—code, version, format,
  cadence/due rule, recipient, and field mappings—must be versioned configuration
  obtained from BoG licensing materials, not hardcoded assumptions. Generation
  requires preparer/checker approval and retains an immutable snapshot/checksum
  plus submission acknowledgement.
- **FR-16.6** **Data protection (DPC / Act 843):** consent capture, PII
  minimization, retention, erasure requests.
- **FR-16.7** **Recordkeeping:** retain transaction & KYC records for the legally
  required period (≥5 years typical).
- **FR-16.8** **Cyber & InfoSec** alignment with BoG Cyber Security Directive
  (access control, logging, incident reporting).

---

## 6. Non-Functional Requirements

| ID | Area | Requirement |
|----|------|-------------|
| **NFR-1** | Availability | ≥ 99.9% monthly for API & portal; planned maintenance windows communicated. |
| **NFR-2** | Performance | Inflow initiation p95 < 500ms (excluding rail); payout enqueue < 300ms; dashboard load < 1.5s. |
| **NFR-3** | Throughput | Sustain ≥ 200 TPS peak (configurable horizontal scaling). |
| **NFR-4** | Consistency | Ledger is source of truth; **exactly-once** postings via idempotency keys; external rails at-least-once with dedup. |
| **NFR-5** | Idempotency | Every mutating API accepts an idempotency key; duplicate returns original result. |
| **NFR-6** | Security | TLS 1.2+ everywhere; secrets in vault; encryption at rest (AES-256) for PII & keys; HSM/KMS for key custody. |
| **NFR-7** | Authentication | **TOTP 2FA mandatory for all human portal logins** (merchant + platform users); short-lived JWT (`mfa: true`) via HttpOnly cookie/BFF; step-up TOTP for sensitive actions; API-key + HMAC for machine/webhook auth (see §12.1.1). |
| **NFR-8** | Authorization | RBAC per actor/role; least privilege; tenant isolation (merchant cannot see others' data). |
| **NFR-9** | Auditability | Immutable audit trail for all financial & config changes. |
| **NFR-10** | Scalability | Stateless app tier; horizontal scaling; one shared multi-tenant DB with pooling, partitioning, targeted indexes, and read replicas where measured necessary; async workers. |
| **NFR-11** | Observability | Centralized logs, metrics (Prometheus), traces; SLO dashboards; alerting. |
| **NFR-12** | Reliability | Retry/backoff, dead-letter queues, circuit breakers on rail calls; graceful degradation. |
| **NFR-13** | Data integrity | DB constraints + double-entry invariants enforced in code; reconciliation catches drift. |
| **NFR-14** | Localization | GHS default currency, GMT timezone, English UI, local number formats. |
| **NFR-15** | Regulatory | Configurable retention, reporting, and screening per BoG/DPC rules. |
| **NFR-16** | Disaster recovery | RPO ≤ 5 min, RTO ≤ 1 hr; automated backups + tested restore. |
| **NFR-17** | Testability | Unit/integration/e2e coverage; sandbox env; contract tests per adapter. |
| **NFR-18** | API versioning | Versioned `/v1/...` endpoints; backward-compatible evolution. |
| **NFR-19** | Shared multi-tenant database | One logical PostgreSQL database for all merchants (no database/schema per merchant); `merchant_id` tenant key, composite/covering/partial indexes, append-only-table partitioning, PgBouncer pooling, prepared statements, cursor pagination, and read replicas/materialised aggregates for reporting (see §8.1). |

---

## 7. Gateway Adapter Architecture

```
                 ┌──────────────────────────────────────────┐
   Merchant ───▶ │              MagmaPay Core               │
   / API         │  Routing ──▶ Adapter Manager ──▶ Adapter  │
                 │  Ledger      (registry)       ┌──────────┐│
                 │  Reconcile ◀── Webhooks ◀─────┤ MTN MoMo ││
                 │  Settlement                   ├──────────┤│
                 │                               │ Vodafone ││
                 │   Config-driven registry:     ├──────────┤│
                 │   rails, fees, limits, health ┤ Airtel   ││
                 │                               ├──────────┤│
                 │                               │ GIP/bank ││
                 │                               ├──────────┤│
                 │                               │ Card PSP ││
                 │                               └──────────┘│
                 └──────────────────────────────────────────┘
```

- **Adapter contract (normalized):** initialize, `initiateInflow`,
  `initiatePayout`, `getStatus(externalRef)`, `parseWebhook(payload)`, `reconcile(statement)`.
- **Registry config fields:** `id, type, name, endpoint, auth_type, credential_ref,
  currency, directions[in/out], capabilities[], fee_schedule, limits, timeout,
  retry_policy, health_check, enabled`.
- **Normalizer:** converts rail-specific status → canonical enum
  (`pending|success|failed|reversed|expired`).
- **Router:** selects adapter by (merchant pref, rail capability, cost, health,
  limits); supports ordered fallback list.
- **Webhook dispatcher:** verifies signature per rail, maps to canonical event,
  enqueues for processing.
- **Resilience:** per-adapter circuit breaker, timeout, retry/backoff, DLQ.
- **Adding a rail** = implement adapter + insert registry config + contract test.
  Core code is untouched.

---

## 8. Domain Model

Key entities (logical; physical schema in implementation plan):

| Entity | Key fields |
|--------|-----------|
| `merchant` | id, legal_name, tier, kyc_status, risk_level, status, default_currency, settings, require_totp |
| `merchant_user` | id, merchant_id, email, role, status, totp_enrolled_at (null = not enrolled) |
| `api_key` | id, merchant_id, prefix, hash, scopes[], env, expires_at, revoked_at |
| `user_totp_credential` | subject_type[merchant_user\|platform_user], subject_id, merchant_id (null for platform), encrypted_secret (AES-256-GCM), last_counter, enrolled_at |
| `user_totp_challenge` | token_hash (SHA-256), subject_type/id, merchant_id, encrypted_secret (enrollment only), enrolling, password_fingerprint, attempts (≤5), expires_at (5 min), consumed_at |
| `user_totp_rate_limit` | subject_type/id, purpose[begin\|verify], window_start, attempts |
| `wallet` | id, merchant_id, currency, available, pending, version |
| `ledger_entry` | id, wallet_id, txn_id, type, debit, credit, balance_after, created_at (immutable) |
| `transaction` | id, merchant_id, type[inflow\|payout\|transfer\|refund\|fee], amount, currency, status, rail_id, external_ref, idempotency_key, fee, settlement_batch_id, settlement_due_at, available_at, created/updated |
| `payout` | id, transaction_id, destination_type[bank|wallet|internal], destination_ref, beneficiary, status, attempts |
| `transfer` | id, from_merchant, to_merchant, amount, fee, status |
| `gateway` (registry) | id, type, name, endpoint, credential_ref, capabilities[], fee_schedule, limits, health, enabled |
| `gateway_event` | id, gateway_id, payload, signature_ok, canonical_event, status |
| `reconciliation` | id, gateway_id, period, matched, unmatched, mismatched, report_ref |
| `float_account` | id, gateway_id, currency, balance, threshold |
| `settlement_policy` | id, merchant_id (nullable = default), gateway_id (nullable), schedule_type[interval\|cron\|daily_cutoff], interval_minutes, cron_expr, cutoff_time, timezone, hold_minutes, business_day_calendar, effective_from/to, enabled |
| `settlement_batch` | id, merchant_id, policy_id, window_start/end, gross_amount, fee_amount, net_amount, txn_count, status[draft\|checking\|approved\|released\|held\|failed], idempotency_key, created/approved/released_at |
| `safeguarding_account` | id, bank_ref, account_type[safeguarding\|operating\|rail_float\|nostro], currency, ledger_account_id, balance, threshold, status |
| `kyc_record` | id, merchant_id, tier, documents[], status, reviewer, reviewed_at |
| `compliance_case` | id, type[sanction\|saru\|threshold], merchant_id, status, notes |
| `regulatory_return_definition` | id, code, name, version, format[csv\|xlsx\|xml\|api\|portal], cadence_rule, due_rule, recipient, field_map, effective_from/to |
| `regulatory_submission` | id, definition_id, period, generated_snapshot_ref, checksum, prepared_by, approved_by, submitted_at, acknowledgement_ref, status |
| `webhook_subscription` | id, merchant_id, url, events[], signing_secret |
| `webhook_delivery` | id, subscription_id, event_id, attempt, status, response |
| `audit_log` | id, actor, action, entity, before, after, ip, ts (immutable) |
| `notification` | id, merchant_id, channel, template, payload, status |
| `erp_integration` | id, merchant_id, type, config, field_map, status |

### 8.1 Shared-Database Multi-Tenancy & Optimisation

**Decision:** all merchants share **one logical PostgreSQL database** and shared
tables. There is no database or schema per merchant. Every merchant-owned row
carries `merchant_id` (`NOT NULL`), enforced by foreign keys/constraints where
practical.

**Tenant isolation**
- Authentication establishes the tenant context; `TenantFilter` propagates it and
  every repository query must include the `merchant_id` predicate. Client-supplied
  `merchant_id` values are never trusted.
- Composite foreign keys/uniqueness (for example `(merchant_id, idempotency_key)`)
  provide defence in depth. PostgreSQL row-level security using a transaction-local
  `app.merchant_id` setting may be enabled on sensitive tables after load testing;
  privileged jobs use explicitly audited break-glass access.
- Automated cross-tenant access tests must fail closed.

**Performance techniques**
- **Pooling:** PgBouncer in transaction-pooling mode; bounded per-service pools;
  prepared statements where the pooling mode/configuration supports them safely.
- **Indexes:** `(merchant_id, created_at DESC, id DESC)` for cursor lists;
  `(merchant_id, status, settlement_due_at)` for settlement selection; unique
  `(merchant_id, idempotency_key)` and `(gateway_id, external_ref)`; covering
  indexes for statements; partial indexes for pending/processing/unmatched rows.
- **Partitioning:** monthly range partitions (by `created_at`) for append-only
  high-volume tables (`ledger_entry`, `transaction`, `gateway_event`,
  `audit_log`). Queries must be bounded by tenant/time to enable partition pruning.
- **Pagination:** keyset/cursor pagination—not deep `OFFSET`—for portal/API lists.
- **Read scaling:** read replicas for portal reads, reporting, and async statement
  generation; the primary remains authoritative for ledger writes and
  read-your-own-write financial checks.
- **Cache carefully:** Redis holds idempotency keys, rate limits, sessions, and
  short-lived non-authoritative aggregates. Wallet balances remain DB/ledger-derived.
- **Rollups:** hourly/daily materialised aggregates for dashboards, cash-flow and
  regulatory volumes; statements are generated from ledger data plus rollups.
- **Query governance:** `pg_stat_statements`, slow-query logging, autovacuum/index
  maintenance, query-plan checks in performance tests, and no unbounded exports.
- **Lifecycle:** archive closed partitions to object storage according to retention
  rules while preserving auditability.

Scale by pooling, partitioning, replicas, and rollups first. Shard by
`merchant_id` only when measurements justify it, because internal B2B transfers and
safeguarding totals span tenants.

---

## 9. API Surface

**Auth:** `Authorization: Bearer <api_key_or_jwt>`; HMAC-signed webhooks.
All endpoints under `/v1`. Idempotency via `Idempotency-Key` header on writes.

| Method | Path | Purpose |
|--------|------|---------|
| POST | `/v1/auth/login` | Portal password login; returns JWT, or a TOTP challenge (no JWT until verified) |
| POST | `/v1/auth/verify-totp` | Verify 6-digit TOTP against challenge; issues JWT with `mfa: true` |
| GET | `/v1/auth/me` | Current portal identity + TOTP/policy state (BFF route guard) |
| POST | `/v1/auth/logout` | Clear BFF session cookies |
| POST | `/v1/payments` | Initiate inflow (payment request) |
| GET | `/v1/payments/{id}` | Payment status |
| POST | `/v1/payouts` | Single payout |
| POST | `/v1/payouts/bulk` | Bulk payout (batch) |
| GET | `/v1/payouts/{id}` | Payout status |
| POST | `/v1/transfers` | Internal B2B transfer |
| GET | `/v1/transactions` | List/filter transactions |
| GET | `/v1/balance` | Wallet balances |
| GET | `/v1/settlements` | Merchant settlement batches and next due window |
| GET | `/v1/settlements/{id}` | Settlement batch detail |
| POST | `/v1/admin/settlement-policies` | (Ops) create/update a configurable settlement schedule |
| POST | `/v1/api-keys` | Create API key |
| DELETE | `/v1/api-keys/{id}` | Revoke key |
| GET | `/v1/statements` | Generate statement |
| GET | `/v1/reports/{type}` | Reports |
| POST | `/v1/webhooks/subscriptions` | Register webhook |
| POST | `/v1/merchants/onboard` | (Ops) onboard merchant |
| GET | `/v1/gateways` | List configured rails (capabilities) |
| POST | `/webhooks/{gateway}` | Rail callback ingress (signed) |

**Responses:** consistent JSON envelope `{ data, error, meta }`; standard error
codes; pagination via `meta`.

---

## 10. Core Transaction Flows

### 10.1 Inflow (collection)
1. Merchant POST `/v1/payments` (idempotency key).
2. Core creates `transaction` (pending), selects adapter per router.
3. Adapter initiates with rail; returns rail reference / instruction.
4. Customer completes on rail; rail sends webhook.
5. Webhook verified → canonical `payment.succeeded` → credit wallet
   (pending→available per settlement), post ledger entries + fee.
6. Duplicate/late webhook deduped by `external_ref`/`idempotency_key`.
7. Merchant notified + `payment.succeeded` webhook fired.

### 10.2 Outflow (payout)
1. Merchant POST `/v1/payouts` (idempotency).
2. Validate beneficiary, limits, balance/float.
3. Debit wallet (pending hold) + post ledger entries + fee.
4. Enqueue async job → adapter `initiatePayout`.
5. Poll/webhook → success → release; failure → reverse ledger, alert.
6. Reconciliation later confirms rail side.

### 10.3 Internal B2B transfer
1. POST `/v1/transfers` between two MagmaPay merchants.
2. Atomic double-entry: debit sender, credit receiver (+ optional platform fee).
3. Both get records + notifications. Instant, no external rail.

### 10.4 Refund / Reversal
- Inflow refund: new outgoing transaction referencing original; ledger reversal pair.
- Payout failure: automatic reversal entry; alert raised.

### 10.5 Reconciliation & configurable settlement
- Ingest each rail statement on its provider cycle → match to `transaction`s →
  flag breaks → produce a `reconciliation` report.
- The scheduler evaluates settlement policies at their configured times (for
  example, every 2 hours), builds idempotent batches of due cleared transactions,
  verifies safeguarding/limits, and moves pending → available.
- Transactions confirmed after a cutoff, held for risk, or blocked by a
  safeguarding break remain pending with a reason and enter a later eligible batch.

---

## 11. Integrations

| Integration | Method | Notes |
|-------------|--------|-------|
| **MTN MoMo** | REST + OAuth | Collections, Disbursements, Webhook |
| **Vodafone Cash** | API/partner | Payout & collect; confirm exact API |
| **AirtelTigo Money** | API/partner | Similar pattern |
| **GhIPSS GIP / gh-link** | Bank API / partner | Instant pay, settlement files |
| **Paystack (aggregator)** | REST + signed webhooks | Stub in `gateways/paystack/`; validate Ghana sandbox/endpoints before live use |
| **Flutterwave (aggregator)** | REST + signed webhooks | Stub in `gateways/flutterwave/`; validate Ghana mobile-money flows before live use |
| **Hubtel (aggregator)** | REST + callbacks | Stub in `gateways/hubtel/`; validate merchant-account endpoints/auth before live use |
| **Card acquirer** | REST | Visa/Mastercard via PSP; PCI scope |
| **KYC provider** | REST | Document + identity verification |
| **Sanctions/PEP** | REST | Screening lists |
| **ERP (Odoo/QuickBooks/Sage/Dynamics)** | Adapter + webhook + GL export | Field mapping (FR-11) |
| **SMS/Email** | Provider API | Notifications (FR-14) |
| **Accounting/GL** | Export + push | Journal entries |

---

## 12. Security & Compliance

### 12.1 Authentication & Authorization
- Portal (human): Merchant Code + email + password, then **mandatory TOTP 2FA**
  for merchant and platform users; short-lived JWT (signed `mfa: true`) held by
  the Nuxt BFF in an HttpOnly cookie (see §12.1.1). Sensitive actions (API-key
  create/rotate, beneficiary add/change, payouts above threshold, settlement-
  policy or role changes) additionally require step-up TOTP re-verification.
- API: API keys (hashed) or OAuth2 client credentials; scopes per key.
- Webhooks: HMAC-SHA256 signature verified before processing.
- RBAC for all roles (§4); tenant isolation enforced at query layer.

### 12.1.1 TOTP two-factor authentication (BusinessDesk model)

Adapted from BusinessDesk's tenant TOTP implementation
(`docs/tenant-two-factor-authentication.md`, migration `004_tenant_totp.sql`):

- **Algorithm:** RFC 6238 SHA-1, 6 digits, 30-second step, ±1 step clock-skew
  tolerance; all backend clocks NTP-synchronised. Secret = 20 random bytes,
  base32-encoded; `otpauth://totp/<issuer>:<account>` URI with issuer `MagmaPay`
  and account label `<merchant_code>/<email>` (`MagmaPay/<email>` for platform
  users). QR codes are generated locally (BFF/browser) — never by an external
  QR service.
- **Login flow:** `POST /v1/auth/login` verifies the password only; it issues
  **no JWT** while 2FA is pending. First enrollment returns the base32 secret,
  issuer and account label **once** (for QR/manual entry); already-enrolled users
  receive a code-only challenge (secret fields absent, saved QR never re-shown).
  `POST /v1/auth/verify-totp` then consumes the challenge and only on success
  issues the JWT. Challenges are opaque, single-use, expire after 5 minutes,
  and are invalidated by a password change (password fingerprint check).
- **Storage & keys:** only SHA-256 challenge hashes are persisted (pending
  enrollment secrets are encrypted). Enrolled secrets are AES-256-GCM encrypted
  with random nonces, AAD-bound to subject + merchant, under a **separate**
  32-byte `TOTP_KEY` (never the JWT signing key), injected from Vault/KMS to
  every replica; missing/wrong key fails closed. Key rotation requires
  re-encrypting credentials (no automatic rotation in v1).
- **Replay & rate limits:** completing a challenge atomically consumes it and
  advances `last_counter`; a counter ≤ `last_counter` is rejected even across
  challenges, and enrollment cannot overwrite an existing credential. Max
  5 attempts per challenge; per-user budgets of 10 challenge creations and
  10 verify attempts per 5-minute window, enforced in PostgreSQL so they are
  shared across replicas (plus edge/IP limits on password guessing). Invalid,
  expired or exhausted challenges return generic 401; infrastructure/key
  failures return generic 503. Passwords, secrets, codes, challenge IDs and
  JWTs are redacted from logs; auth responses are `no-store`.
- **Authorisation:** the signed JWT carries `mfa: true`; when a merchant has
  `require_totp` (default on; platform users always on), `AuthFilter` rejects
  password-only tokens (`mfa: false`/absent) and re-checks that the user is
  active/unlocked and the merchant active — at verification **and** on
  protected requests. Browser sessions go through the BFF: JWT + challenge in
  HttpOnly, Secure, SameSite=Strict cookies, same-origin `/api/auth/*` only;
  no tokens in local/session storage (only the merchant-code hint is remembered).
- **Recovery (v1):** no recovery codes, SMS fallback, public reset endpoint or
  secret lookup. Lost-device recovery is operator-assisted: verify identity
  out-of-band, then in one audited transaction delete the credential and
  invalidate all pending challenges; the next login re-enrolls. Existing JWTs
  are not revoked by password change or authenticator reset (session
  version/denylist is separate hardening). Expired challenges and old
  rate-limit windows are purged by the scheduler.

### 12.2 Data protection
- Encrypt PII at rest (AES-256); TLS 1.2+ in transit.
- Secrets/credentials in vault (HSM/KMS); never in code or config plaintext.
- PII redaction in logs; retention per DPC (Act 843).
- Consent capture; data-subject erasure support.

### 12.3 Payment-specific
- **PCI-DSS** scope minimized (use tokenizing acquirer; never store PANs).
- Double-entry immutability; separation of duties for finance ops.
- Fraud/velocity monitoring; sanctions screening on payouts & merchants.

### 12.4 Ghana regulatory
- **Licensing model:** MagmaPay **holds customer funds**, so it must operate as an
  **Enhanced Payment Service Provider (EPSP)** under the Payment Systems and
  Services Act, 2002 (Act 987), subject to BoG licence conditions on safeguarding,
  liquidity/capital, governance, and reporting (exact conditions to be confirmed
  in licensing).
- **Safeguarding:** customer funds must be segregated from operating funds in
  designated bank/pool accounts and reconciled to customer liabilities (FR-3.8,
  FR-3.9). Operating expenses must not be paid from safeguarded customer balances.
- **AML/CFT:** KYC tiers, sanctions/PEP, transaction monitoring, SAR/STR to FIU.
- **BoG reporting / regulatory returns:** file each prescribed return in BoG's
  required **format** (the template, fields, codes, and file/API structure) by its
  required **cadence** (frequency and deadline—for example monthly, quarterly, or
  annually, as BoG specifies). In plain terms: *format = the form*; *cadence = the
  timetable/deadline*. Definitions are versioned configuration with
  preparer/checker approval, immutable snapshots, checksums, and acknowledgement
  tracking (FR-16.5).
- **Cyber Security Directive:** access control, logging, incident reporting.
- **Recordkeeping:** ≥5 years transaction & KYC retention (confirm exact periods
  in licence/legal review).

---

## 13. Observability

- **Logs:** structured JSON; API access, gateway interactions (PII-redacted),
  audit (immutable). Drogon `AccessLogger` plugin already configured.
- **Metrics:** Prometheus (`PromExporter` plugin present) — TPS, latency,
  success rate per rail, float levels, queue depth, error rates.
- **Tracing:** request IDs propagated across core → adapter → webhook.
- **Alerting:** rail down, low float, reconciliation breaks, fraud spikes,
  SLA breaches.
- **Dashboards:** platform ops + per-merchant portal widgets.

---

## 14. Testing Strategy

| Level | Scope | Tooling (C++/Drogon) |
|-------|-------|----------------------|
| Unit | Ledger math, fee calc, normalization, routing | doctest/Catch2 + Drogon test |
| Integration | Controller ↔ DB ↔ Redis | Drogon test + test DB |
| Contract | Each adapter vs rail spec (sandbox) | Mock rail servers |
| E2E | Full inflow/payout/transfer in sandbox | Scripted + UI |
| Load | Throughput/latency targets (NFR-2/3) | k6 / wrk |
| Security | AuthZ bypass, idempotency, secret leaks | Manual + SAST/DAST |
| Compliance | Retention, audit immutability | Scenario tests |

`test/test_main.cc` already provides the Drogon test harness entrypoint.

---

## 15. Deployment & Infrastructure

- **App tier:** Drogon services (stateless), behind LB, horizontal replicas.
- **Portal frontend/BFF:** Nuxt 4 app container(s) (BusinessDesk design scheme,
  FR-9.12); browsers call same-origin `/api/*` and the Nuxt server proxies to
  Drogon using a server-only upstream origin, keeping JWT/TOTP cookies HttpOnly.
- **Database:** one shared logical PostgreSQL database for all merchants, behind
  PgBouncer; targeted indexes and append-only-table partitioning per §8.1; read
  replicas for reporting/portal reads; versioned migrations.
- **Cache/stream:** Redis (idempotency, rate-limit, pub/sub, job queues via
  Streams or a broker like NATS/RabbitMQ).
- **Workers:** async payout, reconciliation, settlement-scheduler, safeguarding-check, and webhook-delivery consumers.
- **Secrets:** Vault / cloud KMS; config references only.
- **CI/CD:** build (cmake), test, container image, deploy (k8s or VM).
- **Environments:** `sandbox` (simulated rails), `staging`, `production`.
- **Backups:** automated PITR; tested restore (NFR-16).

---

## 16. Assumptions & Open Questions

**Confirmed decisions**
- MagmaPay **holds customer funds** as an EPSP wallet platform, with segregated
  safeguarding accounts and customer-liability reconciliation.
- Settlement timing is **configurable per merchant/rail** (for example, every
  2 hours); no universal T+0/T+1/T+2 assumption is hardcoded.
- All merchants share **one logical PostgreSQL database** using row-level tenancy
  and the optimisation techniques in §8.1; no database/schema per merchant.
- Paystack, Flutterwave, and Hubtel are represented by gateway adapter stubs under
  `gateways/`; direct MTN/Vodafone/AirtelTigo/GIP/card rails remain adapter-based.
- Merchant portal frontend adopts the **BusinessDesk design scheme** (Nuxt 4/Vue 3/
  Tailwind v4 shared layer, deep-green/amber tokens, Sora) rebranded to MagmaPay;
  portal login uses BusinessDesk-model **TOTP 2FA** (§12.1.1).

**Assumptions**
- MagmaPay will obtain/operate under the applicable BoG EPSP licence.
- Default currency GHS; multi-currency is a later phase.
- PostgreSQL + Redis + Drogon is the implementation stack (per repo).

**Open questions (to confirm with BoG/legal/product/providers)**
1. Exact BoG EPSP licence conditions, prescribed return templates/formats,
   cadences/deadlines, validation rules, and submission channels. The system is
   designed for versioned return definitions; the templates/deadlines themselves
   must come from BoG licensing materials.
2. Safeguarding bank/account legal structure and any liquidity/capital evidence
   required by the licence.
3. Exact production/sandbox API specifications and credentials for Vodafone Cash,
   AirtelTigo Money, Paystack Ghana, Flutterwave Ghana, and Hubtel. The aggregator
   stubs document representative details only and must be validated before live use.
4. Default settlement policies by merchant tier/rail, including hold periods,
   cutoffs, weekends/holidays, and risk holds (the mechanism is configurable).
5. Expected merchant count, TPS, and data retention volumes used for initial
   database sizing and partition intervals.
6. Consumer P2P inclusion in v1 or later?
7. Confirm v1 lost-device recovery is operator-assisted only (no recovery codes
   or SMS fallback), following the BusinessDesk model; and confirm the MagmaPay
   brand token values (proposed: BusinessDesk Forest defaults, §FR-9.12).
