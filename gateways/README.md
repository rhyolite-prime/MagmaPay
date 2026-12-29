# Gateway Adapters

MagmaPay connects to every payment rail through a **configuration + adapter**
pattern (see `docs/SPECIFICATION.md` §7, FR-1). Adding a rail = new adapter
class + `gateway` table row; the core (router, ledger, portal) never changes.

## Contract

All adapters implement `GatewayAdapter` (`GatewayAdapter.h`, Phase 2 coroutine
contract):

- `configure(cfg)` — declarative config from the registry (FR-1.3).
- `initiateInflow` / `initiatePayout` / `checkStatus` — normalized async
  operations; throw `GatewayError` (`retryable` flag drives router fallback).
- `verifyWebhook` / `parseWebhook` — signature check + normalization to
  `WebhookPayload` (`canonical_event`, `status_hint`, `external_ref`).
- `probeHealth()` — cheap liveness probe for `GatewayHealthPlugin` (FR-1.7).

Shared types (`GatewayTypes.h`): `CanonicalStatus`, `GatewayConfig`,
`InflowRequest/Result`, `PayoutRequest/Result`, `WebhookPayload`, `GatewayError`.
Provider HTTP goes through `ProviderHttp` (`ProviderHttp.h`): one Drogon
HttpClient call per operation, provider errors mapped to `GatewayError` codes
(`auth_failed`, `provider_unavailable`, `provider_rejected`, `timeout`,
`malformed_response`, `gateway_not_configured`, `unsupported_operation`).

## Registry, router, health

- `registry/GatewayRegistry` — factory (`createAdapter` by `type`), loads
  `gateway` rows at startup (`loadFromDatabase`, migration 003 seeds),
  JSON-array overrides (`loadFromConfig`), capability queries, outcome
  counters + health states (`up|degraded|down|disabled|unknown`), and a
  secret-free `snapshotJson()` served by `GET /v1/gateways` (platform realm).
- `registry/GatewayRouter` — policy ranking (preferred gateway → health →
  `fee_bps` → id) with limit/currency filtering and ordered fallback on
  retryable errors (FR-1.5/1.6). `down` rails are excluded automatically.
- `plugins/GatewayHealthPlugin` — every 60s probes enabled adapters and
  records outcomes (FR-1.7). Registered in `config.json` plugins.

## Adapters

| Folder | Rail | Collect | Payout | Amounts | Webhook verification |
|--------|------|---------|--------|---------|----------------------|
| `mtn/` | MTN MoMo Collection | `POST /collection/v1_0/requesttopay` (OAuth token via `POST /collection/token/`, Basic apiUser:apiKey + subscription key) | — (disbursement is a separate MTN product; throws `unsupported_operation`) | major-unit strings | callback-secret equality when configured; fails closed otherwise (Phase 3: IP allowlist + status recheck) |
| `paystack/` | Paystack | `POST /transaction/initialize` | recipient + `POST /transfer` | **minor units direct** | hex HMAC-SHA512 of raw body |
| `flutterwave/` | Flutterwave | `POST /payments` (hosted link) | `POST /transfers` | major units | hex HMAC-SHA256, or legacy `verif-hash` == secret |
| `hubtel/` | Hubtel | `POST .../receive/mobilemoney` | `POST .../send/mobilemoney` | major units | hex HMAC-SHA256 when callback secret configured; fails closed otherwise |
| `mock/` | Mock (tests/sandbox) | in-process | in-process | minor units | signature == `mock_ok` |

Status mapping per rail lives in each adapter's `mapStatus()` + `parseWebhook()`
(charge/transfer events → `payment.succeeded|failed`, `payout.succeeded|failed|reversed`).

## Secrets (Phase 2)

Credentials are never in the DB or source — only `credential_ref`. Phase 2
resolves `<credential_ref>` (and `<credential_ref>.<name>` sub-credentials)
from environment variables: `MAGMAPAY_SECRET_` + reference uppercased with
non-alphanumerics as `_`. Examples:

```
MAGMAPAY_SECRET_GATEWAY_MTN_COLLECTION_SUBSCRIPTION_KEY=...
MAGMAPAY_SECRET_GATEWAY_MTN_COLLECTION_API_USER_ID=...
MAGMAPAY_SECRET_GATEWAY_MTN_COLLECTION_API_KEY=...
MAGMAPAY_SECRET_GATEWAY_PAYSTACK=sk_test_...
MAGMAPAY_SECRET_GATEWAY_FLUTTERWAVE=FLWSECK_TEST-...
MAGMAPAY_SECRET_GATEWAY_HUBTEL_CLIENT_ID=...
MAGMAPAY_SECRET_GATEWAY_HUBTEL_CLIENT_SECRET=...
```

Vault/KMS replaces the env lookup behind `GatewayAdapter::resolveSecret` in
Phase 8. Missing secrets fail closed (`gateway_not_configured`, retryable so
the router falls back; webhook verification returns false).

## Sandbox status — read before production

Endpoint paths, auth schemes, amount units and signature algorithms above
follow current provider documentation, implemented in Phase 2. They have
**not** yet been validated against live sandbox credentials (none are
available in the dev environment). Per FR-1.11, do not promote any rail to
production traffic until its sandbox flows (initiate → webhook → status)
are exercised end-to-end and any provider differences recorded here.

## Add a new rail

1. Create `gateways/<rail>/<Rail>Adapter.h/.cc` subclassing `GatewayAdapter`.
2. Implement the contract; map provider status → `CanonicalStatus`.
3. Register the `type` in `GatewayRegistry::createAdapter` + CMake aux dir.
4. Insert a `gateway` row (`id`, `type`, `base_url`, `credential_ref`,
   `capabilities`, `fee_schedule`, `limits`, `account_id`). No core changes.
5. Add contract tests (webhook verify/parse vectors) under `test/`.
