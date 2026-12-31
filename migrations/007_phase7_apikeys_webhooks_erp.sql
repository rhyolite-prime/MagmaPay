-- Phase 7: merchant API keys (FR-8), outbound webhooks (FR-10), ERP
-- integrations (FR-11).
--  * merchant_api_key: hashed-at-rest keys (SHA-256 of the full token),
--    publishable vs secret, live/sandbox, comma-separated scopes,
--    per-key rate limit, expiry/revocation. Only prefix+last4 are shown
--    after creation; the full secret is returned exactly once.
--  * api_key_usage: one row per API-key-authenticated request (FR-8.4).
--  * webhook_subscription + webhook_delivery: HMAC-signed, at-least-once
--    delivery of outbox events with retry/backoff and replay. Signing
--    secrets are AES-256-GCM sealed (TotpService) with AAD bound to the
--    subscription; the plaintext secret is shown once at creation.
--  * erp_connection + erp_sync_log: provider adapter config (Odoo /
--    QuickBooks / Sage / generic), merchant field mapping (JSON), sync
--    audit. Financial push/pull happens through the ErpService.
BEGIN;

CREATE TABLE IF NOT EXISTS merchant_api_key (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id         uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    name                text NOT NULL,
    kind                text NOT NULL DEFAULT 'secret'
                        CHECK (kind IN ('secret', 'publishable')),
    environment         text NOT NULL DEFAULT 'sandbox'
                        CHECK (environment IN ('live', 'sandbox')),
    key_lookup          text NOT NULL UNIQUE,   -- public id segment of the token
    key_hash            text NOT NULL UNIQUE,   -- SHA-256 hex of the full token
    key_prefix          text NOT NULL,          -- e.g. 'mp_live_ab12cdef'
    key_last4           text NOT NULL,
    scopes              text NOT NULL DEFAULT '',  -- comma-separated, canonical
    rate_limit_per_minute integer NOT NULL DEFAULT 600
                        CHECK (rate_limit_per_minute > 0 AND rate_limit_per_minute <= 100000),
    expires_at          timestamptz,
    revoked_at          timestamptz,
    last_used_at        timestamptz,
    last_used_ip        text NOT NULL DEFAULT '',
    created_by_type     text NOT NULL DEFAULT '',
    created_by_id       uuid,
    created_at          timestamptz NOT NULL DEFAULT now(),
    updated_at          timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS merchant_api_key_merchant_idx
    ON merchant_api_key (merchant_id, created_at DESC);
CREATE INDEX IF NOT EXISTS merchant_api_key_active_idx
    ON merchant_api_key (merchant_id) WHERE revoked_at IS NULL;

CREATE TABLE IF NOT EXISTS api_key_usage (
    id          bigserial PRIMARY KEY,
    api_key_id  uuid NOT NULL REFERENCES merchant_api_key(id) ON DELETE CASCADE,
    merchant_id uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    method      text NOT NULL DEFAULT '',
    path        text NOT NULL DEFAULT '',
    ip_address  text NOT NULL DEFAULT '',
    user_agent  text NOT NULL DEFAULT '',
    created_at  timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS api_key_usage_key_idx
    ON api_key_usage (api_key_id, created_at DESC);

CREATE TABLE IF NOT EXISTS webhook_subscription (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id         uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    url                 text NOT NULL,
    description         text NOT NULL DEFAULT '',
    events              text NOT NULL DEFAULT 'payment.succeeded',  -- comma-separated; '*' = all
    signing_secret_sealed text NOT NULL,  -- AES-256-GCM, AAD webhook:<id>:<merchant>
    status              text NOT NULL DEFAULT 'active'
                        CHECK (status IN ('active', 'disabled')),
    created_by_id       uuid,
    created_at          timestamptz NOT NULL DEFAULT now(),
    updated_at          timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS webhook_subscription_merchant_idx
    ON webhook_subscription (merchant_id, created_at DESC);

CREATE TABLE IF NOT EXISTS webhook_delivery (
    id                uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    subscription_id   uuid NOT NULL REFERENCES webhook_subscription(id) ON DELETE CASCADE,
    merchant_id       uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    outbox_event_id   uuid,
    event_type        text NOT NULL,
    event_dedupe      text NOT NULL DEFAULT '',
    payload           jsonb NOT NULL DEFAULT '{}'::jsonb,
    status            text NOT NULL DEFAULT 'pending'
                      CHECK (status IN ('pending', 'processing', 'delivered', 'failed', 'dead')),
    attempts          integer NOT NULL DEFAULT 0 CHECK (attempts >= 0),
    last_attempt_at   timestamptz,
    next_attempt_at   timestamptz NOT NULL DEFAULT now(),
    last_response_status integer,
    last_error        text NOT NULL DEFAULT '',
    delivered_at      timestamptz,
    created_at        timestamptz NOT NULL DEFAULT now(),
    updated_at        timestamptz NOT NULL DEFAULT now()
);
CREATE UNIQUE INDEX IF NOT EXISTS webhook_delivery_dedupe_idx
    ON webhook_delivery (subscription_id, outbox_event_id)
    WHERE outbox_event_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS webhook_delivery_due_idx
    ON webhook_delivery (next_attempt_at) WHERE status IN ('pending', 'failed');
CREATE INDEX IF NOT EXISTS webhook_delivery_sub_idx
    ON webhook_delivery (subscription_id, created_at DESC);

CREATE TABLE IF NOT EXISTS erp_connection (
    id            uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id   uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    provider      text NOT NULL CHECK (provider IN ('generic', 'odoo', 'quickbooks', 'sage')),
    name          text NOT NULL,
    base_url      text NOT NULL DEFAULT '',
    api_key_ref   text NOT NULL DEFAULT '',
    field_mapping jsonb NOT NULL DEFAULT '{}'::jsonb,
    status        text NOT NULL DEFAULT 'active' CHECK (status IN ('active', 'disabled')),
    last_sync_at  timestamptz,
    created_at    timestamptz NOT NULL DEFAULT now(),
    updated_at    timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS erp_connection_merchant_idx
    ON erp_connection (merchant_id, created_at DESC);

CREATE TABLE IF NOT EXISTS erp_sync_log (
    id            uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    connection_id uuid NOT NULL REFERENCES erp_connection(id) ON DELETE CASCADE,
    merchant_id   uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    kind          text NOT NULL CHECK (kind IN ('pull', 'push', 'export')),
    window_from   date,
    window_to     date,
    record_count  integer NOT NULL DEFAULT 0 CHECK (record_count >= 0),
    status        text NOT NULL CHECK (status IN ('success', 'failed')),
    error_message text NOT NULL DEFAULT '',
    created_at    timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS erp_sync_log_conn_idx
    ON erp_sync_log (connection_id, created_at DESC);

COMMIT;
