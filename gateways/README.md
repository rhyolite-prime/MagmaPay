# Gateway Adapters

MagmaPay connects to every payment rail through a **configuration + adapter**
pattern (see `docs/SPECIFICATION.md` §7). Adding Paystack, Flutterwave, Hubtel,
MTN MoMo, GIP, or a card PSP requires **no change to the core** -- only a new
adapter subclass plus a registry config row.

## Contract
All adapters implement `GatewayAdapter` (`GatewayAdapter.h`):
- `configure(cfg)` -- load declarative config (base url, credential ref, caps).
- `initiateInflow` / `initiatePayout` / `checkStatus` -- normalized operations.
- `verifyWebhook` / `parseWebhook` -- signature check + normalization.

Shared types (`GatewayTypes.h`): `CanonicalStatus`, `GatewayConfig`,
`InflowRequest/Result`, `PayoutRequest/Result`, `WebhookPayload`.

The `GatewayRegistry` (`registry/`) loads enabled adapters from config/DB and
lets the router pick capable rails (FR-1.5).

## Stubbed adapters (this folder)
| Folder       | Provider    | Collect endpoint              | Payout endpoint      | Webhook signature                       |
|--------------|-------------|-------------------------------|----------------------|------------------------------------------|
| `paystack/`    | Paystack    | `/transaction/initialize`     | `/transfer`          | HMAC-SHA512 (`x-paystack-signature`)     |
| `flutterwave/` | Flutterwave | `/payments`, `/charges?...mm` | `/transfers`         | `verif-hash` / HMAC-SHA256               |
| `hubtel/`      | Hubtel      | `receive/mobilemoney`         | `send/mobilemoney`   | Basic / HMAC per Hubtel docs             |

These `.cc` files are **intentional stubs**: the endpoint paths, auth scheme,
request fields, and webhook-signature algorithm are real, but the HTTP calls and
JSON parsing are marked `TODO` pending the Phase 2 wiring (secret store, Drogon
`HttpClient`, ledger callbacks). They are **not yet added to the CMake build** --
wire them in during Phase 2.

## Add a new rail
1. Create `gateways/<rail>/<Rail>Adapter.h/.cc` subclassing `GatewayAdapter`.
2. Implement the 5 methods; map provider status -> `CanonicalStatus`.
3. Register it in `GatewayRegistry::loadFromConfig` by `type`.
4. Insert a `gateway` row (`id`, `type`, `base_url`, `credential_ref`, `capabilities`).
No core code changes.
