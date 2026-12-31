-- MagmaPay migration 001_foundation
-- Phase 0 base schema: one shared logical PostgreSQL database for all
-- merchants (row-level tenancy via merchant_id). Conventions (Spec §8.1):
--   * money as integer minor units (pesewas) — never floating point
--   * append-only ledger, corrections are reversing entries
--   * targeted indexes for tenant timelines, idempotency, settlement selection
--   * monthly range partitioning of the high-volume ledger_entry table
-- Apply: psql "$DATABASE_URL" -v ON_ERROR_STOP=1 -f migrations/001_foundation.sql

BEGIN;

-- gen_random_uuid() is core since PostgreSQL 13; no pgcrypto dependency.

-- pg_stat_statements must be in shared_preload_libraries (set in
-- docker-compose); tolerate environments where it is not preloaded.
DO $$
BEGIN
    CREATE EXTENSION IF NOT EXISTS pg_stat_statements;
EXCEPTION WHEN OTHERS THEN
    RAISE NOTICE 'pg_stat_statements unavailable (needs shared_preload_libraries): %', SQLERRM;
END $$;

CREATE OR REPLACE FUNCTION set_updated_at() RETURNS trigger
LANGUAGE plpgsql AS $$
BEGIN
    NEW.updated_at := now();
    RETURN NEW;
END $$;

-- ---------------------------------------------------------------------------
-- merchant (tenant) + portal users
-- ---------------------------------------------------------------------------
CREATE TABLE merchant (
    id               uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_code    text NOT NULL UNIQUE,           -- login tenant resolver (not a secret)
    legal_name       text NOT NULL,
    tier             text NOT NULL DEFAULT 'registered_company'
                     CHECK (tier IN ('individual','sole_proprietor','registered_company')),
    kyc_status       text NOT NULL DEFAULT 'draft'
                     CHECK (kyc_status IN ('draft','submitted','under_review','approved','rejected','suspended')),
    risk_level       text NOT NULL DEFAULT 'medium'
                     CHECK (risk_level IN ('low','medium','high')),
    status           text NOT NULL DEFAULT 'pending'
                     CHECK (status IN ('pending','active','suspended','terminated')),
    default_currency char(3) NOT NULL DEFAULT 'GHS',
    require_totp     boolean NOT NULL DEFAULT true,  -- portal 2FA policy (Spec §12.1.1)
    settings         jsonb NOT NULL DEFAULT '{}'::jsonb,
    created_at       timestamptz NOT NULL DEFAULT now(),
    updated_at       timestamptz NOT NULL DEFAULT now()
);
COMMENT ON TABLE merchant IS 'Tenant. One shared DB for all merchants; isolation by merchant_id.';

CREATE TABLE merchant_user (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id     uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    email           text NOT NULL,                    -- stored lower-cased by the app
    role            text NOT NULL DEFAULT 'staff'
                    CHECK (role IN ('admin','finance','developer','staff','viewer')),
    status          text NOT NULL DEFAULT 'invited'
                    CHECK (status IN ('invited','active','disabled','locked')),
    totp_enrolled_at timestamptz,                     -- null = TOTP not yet enrolled
    last_login_at   timestamptz,
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now(),
    UNIQUE (merchant_id, email)
);
CREATE INDEX merchant_user_merchant_idx ON merchant_user (merchant_id, created_at DESC);

-- ---------------------------------------------------------------------------
-- wallet (customer-funds liability balance per merchant/currency)
-- ---------------------------------------------------------------------------
CREATE TABLE wallet (
    id            uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id   uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    currency      char(3) NOT NULL DEFAULT 'GHS',
    available_minor bigint NOT NULL DEFAULT 0 CHECK (available_minor >= 0),
    pending_minor   bigint NOT NULL DEFAULT 0 CHECK (pending_minor >= 0),
    version       bigint NOT NULL DEFAULT 0,          -- optimistic-lock counter
    created_at    timestamptz NOT NULL DEFAULT now(),
    updated_at    timestamptz NOT NULL DEFAULT now(),
    UNIQUE (merchant_id, currency)
);

-- ---------------------------------------------------------------------------
-- gateway registry (config-driven rails, FR-1.1/FR-1.3)
-- ---------------------------------------------------------------------------
CREATE TABLE gateway (
    id             text PRIMARY KEY,                  -- slug: paystack, mtn_momo, ...
    type           text NOT NULL,
    name           text NOT NULL,
    base_url       text NOT NULL DEFAULT '',
    credential_ref text NOT NULL DEFAULT '',          -- secret-store reference, never a secret
    currency       char(3) NOT NULL DEFAULT 'GHS',
    capabilities   jsonb NOT NULL DEFAULT '[]'::jsonb,
    fee_schedule   jsonb NOT NULL DEFAULT '{}'::jsonb,
    limits         jsonb NOT NULL DEFAULT '{}'::jsonb,
    timeout_ms     integer NOT NULL DEFAULT 30000 CHECK (timeout_ms > 0),
    enabled        boolean NOT NULL DEFAULT false,
    health_status  text NOT NULL DEFAULT 'unknown'
                   CHECK (health_status IN ('unknown','up','down','degraded')),
    created_at     timestamptz NOT NULL DEFAULT now(),
    updated_at     timestamptz NOT NULL DEFAULT now()
);

-- ---------------------------------------------------------------------------
-- settlement policies + batches (configurable schedules, FR-7.4/7.7)
-- ---------------------------------------------------------------------------
CREATE TABLE settlement_policy (
    id                    uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id           uuid REFERENCES merchant(id) ON DELETE CASCADE,  -- null = default
    gateway_id            text REFERENCES gateway(id),                      -- null = all rails
    schedule_type         text NOT NULL
                          CHECK (schedule_type IN ('interval','cron','daily_cutoff')),
    interval_minutes      integer CHECK (interval_minutes IS NULL OR interval_minutes > 0),
    cron_expr             text,
    cutoff_time           time,
    timezone              text NOT NULL DEFAULT 'Africa/Accra',
    hold_minutes          integer NOT NULL DEFAULT 0 CHECK (hold_minutes >= 0),
    business_day_calendar text NOT NULL DEFAULT 'GH',
    effective_from        timestamptz NOT NULL DEFAULT now(),
    effective_to          timestamptz,
    enabled               boolean NOT NULL DEFAULT true,
    created_at            timestamptz NOT NULL DEFAULT now(),
    updated_at            timestamptz NOT NULL DEFAULT now(),
    CHECK (schedule_type <> 'interval' OR interval_minutes IS NOT NULL),
    CHECK (schedule_type <> 'cron' OR cron_expr IS NOT NULL),
    CHECK (schedule_type <> 'daily_cutoff' OR cutoff_time IS NOT NULL),
    CHECK (effective_to IS NULL OR effective_from IS NULL OR effective_to > effective_from)
);
CREATE INDEX settlement_policy_lookup_idx
    ON settlement_policy (merchant_id, gateway_id, enabled, effective_from DESC);

CREATE TABLE settlement_batch (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id     uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    policy_id       uuid NOT NULL REFERENCES settlement_policy(id),
    window_start    timestamptz NOT NULL,
    window_end      timestamptz NOT NULL,
    gross_minor     bigint NOT NULL DEFAULT 0 CHECK (gross_minor >= 0),
    fee_minor       bigint NOT NULL DEFAULT 0 CHECK (fee_minor >= 0),
    net_minor       bigint NOT NULL DEFAULT 0 CHECK (net_minor >= 0),
    txn_count       integer NOT NULL DEFAULT 0 CHECK (txn_count >= 0),
    status          text NOT NULL DEFAULT 'draft'
                    CHECK (status IN ('draft','checking','approved','released','held','failed')),
    idempotency_key text NOT NULL,
    approved_at     timestamptz,
    released_at     timestamptz,
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now(),
    UNIQUE (merchant_id, idempotency_key)
);
CREATE INDEX settlement_batch_window_idx
    ON settlement_batch (merchant_id, window_start DESC, id DESC);

-- ---------------------------------------------------------------------------
-- safeguarding pool accounts (customer funds backing, FR-3.8/3.9)
-- ---------------------------------------------------------------------------
CREATE TABLE safeguarding_account (
    id                uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    bank_ref          text NOT NULL UNIQUE,
    account_type      text NOT NULL
                      CHECK (account_type IN ('safeguarding','operating','rail_float','nostro')),
    currency          char(3) NOT NULL DEFAULT 'GHS',
    ledger_account_code text NOT NULL DEFAULT '',
    balance_minor     bigint NOT NULL DEFAULT 0 CHECK (balance_minor >= 0),
    threshold_minor   bigint NOT NULL DEFAULT 0 CHECK (threshold_minor >= 0),
    status            text NOT NULL DEFAULT 'active'
                      CHECK (status IN ('active','suspended','closed')),
    created_at        timestamptz NOT NULL DEFAULT now(),
    updated_at        timestamptz NOT NULL DEFAULT now()
);

-- ---------------------------------------------------------------------------
-- transaction (money movement record; ledger_entry carries the postings)
-- ---------------------------------------------------------------------------
CREATE TABLE "transaction" (
    id                      uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id             uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    wallet_id               uuid NOT NULL REFERENCES wallet(id),
    type                    text NOT NULL
                            CHECK (type IN ('inflow','payout','transfer','refund','fee','reversal')),
    status                  text NOT NULL DEFAULT 'pending'
                            CHECK (status IN ('pending','processing','succeeded','failed','reversed','expired')),
    amount_minor            bigint NOT NULL CHECK (amount_minor >= 0),
    fee_minor               bigint NOT NULL DEFAULT 0 CHECK (fee_minor >= 0),
    currency                char(3) NOT NULL DEFAULT 'GHS',
    rail_id                 text REFERENCES gateway(id),
    external_ref            text,
    idempotency_key         text NOT NULL,
    counterparty_merchant_id uuid REFERENCES merchant(id),
    settlement_batch_id     uuid REFERENCES settlement_batch(id),
    settlement_due_at       timestamptz,
    available_at            timestamptz,
    created_at              timestamptz NOT NULL DEFAULT now(),
    updated_at              timestamptz NOT NULL DEFAULT now(),
    UNIQUE (merchant_id, idempotency_key)
);
CREATE INDEX transaction_timeline_idx
    ON "transaction" (merchant_id, created_at DESC, id DESC);
CREATE INDEX transaction_settlement_due_idx
    ON "transaction" (merchant_id, status, settlement_due_at);
CREATE UNIQUE INDEX transaction_external_ref_idx
    ON "transaction" (rail_id, external_ref) WHERE external_ref IS NOT NULL;
CREATE INDEX transaction_batch_idx
    ON "transaction" (settlement_batch_id) WHERE settlement_batch_id IS NOT NULL;

-- ---------------------------------------------------------------------------
-- ledger_entry (append-only double-entry lines; monthly partitions)
-- ---------------------------------------------------------------------------
CREATE TABLE ledger_entry (
    id                bigint GENERATED ALWAYS AS IDENTITY,
    wallet_id         uuid NOT NULL REFERENCES wallet(id),
    merchant_id       uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    transaction_id    uuid REFERENCES "transaction"(id),
    account_code      text NOT NULL,
    direction         text NOT NULL CHECK (direction IN ('debit','credit')),
    amount_minor      bigint NOT NULL CHECK (amount_minor > 0),
    currency          char(3) NOT NULL DEFAULT 'GHS',
    balance_after_minor bigint,                       -- wallet lines only; null for platform accounts
    reference         text,
    idempotency_key   text,
    created_at        timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (id, created_at)
) PARTITION BY RANGE (created_at);

DO $$
DECLARE
    m    date := DATE '2026-01-01';
    last date := DATE '2027-07-01';
BEGIN
    WHILE m < last LOOP
        EXECUTE format(
            'CREATE TABLE IF NOT EXISTS ledger_entry_%s PARTITION OF ledger_entry '
            'FOR VALUES FROM (%L) TO (%L)',
            to_char(m, 'YYYY_MM'), m, (m + interval '1 month')::date);
        m := m + interval '1 month';
    END LOOP;
END $$;
CREATE TABLE IF NOT EXISTS ledger_entry_default PARTITION OF ledger_entry DEFAULT;

CREATE INDEX ledger_entry_wallet_time_idx
    ON ledger_entry (wallet_id, created_at DESC, id DESC);
CREATE INDEX ledger_entry_merchant_time_idx
    ON ledger_entry (merchant_id, created_at DESC, id DESC);
CREATE INDEX ledger_entry_transaction_idx
    ON ledger_entry (transaction_id, created_at) WHERE transaction_id IS NOT NULL;
COMMENT ON TABLE ledger_entry IS 'Append-only; never UPDATE/DELETE. Partition pruning needs tenant+time bounds.';

-- ---------------------------------------------------------------------------
-- updated_at triggers (ledger_entry is append-only: intentionally none)
-- ---------------------------------------------------------------------------
CREATE TRIGGER merchant_set_updated_at BEFORE UPDATE ON merchant
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();
CREATE TRIGGER merchant_user_set_updated_at BEFORE UPDATE ON merchant_user
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();
CREATE TRIGGER wallet_set_updated_at BEFORE UPDATE ON wallet
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();
CREATE TRIGGER gateway_set_updated_at BEFORE UPDATE ON gateway
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();
CREATE TRIGGER settlement_policy_set_updated_at BEFORE UPDATE ON settlement_policy
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();
CREATE TRIGGER settlement_batch_set_updated_at BEFORE UPDATE ON settlement_batch
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();
CREATE TRIGGER safeguarding_account_set_updated_at BEFORE UPDATE ON safeguarding_account
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();
CREATE TRIGGER transaction_set_updated_at BEFORE UPDATE ON "transaction"
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

COMMIT;
