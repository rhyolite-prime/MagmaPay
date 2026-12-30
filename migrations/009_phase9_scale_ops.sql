-- ===========================================================================
-- MagmaPay migration 009 — Phase 9: launch, scale & DR (Spec §8.1, NFR-2/3/16)
--   * audit_log converted to monthly RANGE partitions (append-only archive
--     lifecycle; immutable + GUC-scrub triggers preserved).
--   * Partition-maintenance functions: ensure future monthly partitions for
--     ledger_entry / audit_log (called by the hourly maintenance tick).
--   * reporting_daily_rollup materialised aggregates + refresh functions;
--     cash-flow/volume reports read rollups for closed days + live today.
--   * `transaction` stays unpartitioned by deliberate decision: it carries
--     unique (merchant_id, idempotency_key) and is the FK target of
--     ledger_entry/settlement_item; partitioning it would force composite
--     keys through every service for no measured benefit (§8.1: shard/
--     partition only on measured need).
--   * Retention/pruning config for high-volume operational tables.
--   * Additional rail seeds (Vodafone/Telecel, AirtelTigo, GhIPSS, card PSP)
--     — disabled pending sandbox validation (FR-1.4, see docs/OPERATIONS.md).
-- Idempotent: safe to re-run.
-- ===========================================================================

BEGIN;

-- ---------------------------------------------------------------------------
-- Query governance: pg_stat_statements (needs shared_preload_libraries in
-- production images; guarded so restricted environments don't fail).
-- ---------------------------------------------------------------------------
DO $$
BEGIN
    CREATE EXTENSION IF NOT EXISTS pg_stat_statements;
EXCEPTION WHEN OTHERS THEN
    RAISE NOTICE 'pg_stat_statements unavailable in this environment: %', SQLERRM;
END $$;

-- ---------------------------------------------------------------------------
-- audit_log -> monthly partitioning (rebuild; no inbound FKs reference it)
-- ---------------------------------------------------------------------------
DO $$
BEGIN
    IF EXISTS (SELECT 1 FROM pg_partitioned_table
               WHERE partrelid = 'audit_log'::regclass) THEN
        RAISE NOTICE 'audit_log already partitioned; skipping conversion';
    ELSE
        EXECUTE $mig$
            CREATE TABLE audit_log_part (
                id                    bigint GENERATED ALWAYS AS IDENTITY,
                actor_type            text NOT NULL
                                      CHECK (actor_type IN ('platform_user','merchant_user','system','gateway','api_key')),
                actor_id              text NOT NULL DEFAULT '',
                actor_email           text NOT NULL DEFAULT '',
                merchant_id           uuid REFERENCES merchant(id) ON DELETE SET NULL,
                action                text NOT NULL,
                entity_type           text NOT NULL DEFAULT '',
                entity_id             text NOT NULL DEFAULT '',
                before_state          jsonb NOT NULL DEFAULT '{}'::jsonb,
                after_state           jsonb NOT NULL DEFAULT '{}'::jsonb,
                ip_address            text NOT NULL DEFAULT '',
                created_at            timestamptz NOT NULL DEFAULT now(),
                retention_scrubbed_at timestamptz,
                PRIMARY KEY (id, created_at)
            ) PARTITION BY RANGE (created_at)
        $mig$;
    END IF;
END $$;

DO $$
DECLARE
    m    date := DATE '2025-01-01';
    last date := DATE '2028-01-01';
BEGIN
    IF to_regclass('audit_log_part') IS NULL THEN
        RETURN;
    END IF;
    WHILE m < last LOOP
        EXECUTE format(
            'CREATE TABLE IF NOT EXISTS audit_log_%s PARTITION OF audit_log_part '
            'FOR VALUES FROM (%L) TO (%L)',
            to_char(m, 'YYYY_MM'), m, (m + interval '1 month')::date);
        m := m + interval '1 month';
    END LOOP;
    EXECUTE 'CREATE TABLE IF NOT EXISTS audit_log_default '
            'PARTITION OF audit_log_part DEFAULT';
END $$;

DO $$
DECLARE
    part_oid oid := to_regclass('audit_log_part');
BEGIN
    IF part_oid IS NOT NULL
       AND EXISTS (SELECT 1 FROM pg_partitioned_table
                   WHERE partrelid = part_oid) THEN
        EXECUTE $mig$
            INSERT INTO audit_log_part (id, actor_type, actor_id, actor_email,
                merchant_id, action, entity_type, entity_id, before_state,
                after_state, ip_address, created_at, retention_scrubbed_at)
            OVERRIDING SYSTEM VALUE
            SELECT id, actor_type, actor_id, actor_email, merchant_id, action,
                   entity_type, entity_id, before_state, after_state,
                   ip_address, created_at, retention_scrubbed_at
            FROM audit_log
        $mig$;
        EXECUTE 'DROP TABLE audit_log';
        EXECUTE 'ALTER TABLE audit_log_part RENAME TO audit_log';
        -- Identity sequence follows the column; restart after the max copied id.
        EXECUTE format(
            'SELECT setval(pg_get_serial_sequence(%L, %L), '
            'COALESCE((SELECT MAX(id) FROM audit_log), 1), true)',
            'audit_log', 'id');
    END IF;
END $$;

CREATE INDEX IF NOT EXISTS audit_log_created_idx
    ON audit_log (created_at DESC, id DESC);
CREATE INDEX IF NOT EXISTS audit_log_merchant_idx
    ON audit_log (merchant_id, created_at DESC, id DESC);
CREATE INDEX IF NOT EXISTS audit_log_entity_idx
    ON audit_log (entity_type, entity_id, created_at DESC);
CREATE INDEX IF NOT EXISTS audit_log_action_idx
    ON audit_log (action, created_at DESC);

DROP TRIGGER IF EXISTS audit_log_no_mutate ON audit_log;
CREATE TRIGGER audit_log_no_mutate
    BEFORE UPDATE OR DELETE ON audit_log
    FOR EACH ROW EXECUTE FUNCTION audit_log_immutable();

-- ---------------------------------------------------------------------------
-- Partition maintenance: create missing monthly partitions on demand.
-- ---------------------------------------------------------------------------
CREATE OR REPLACE FUNCTION ensure_ledger_entry_partitions(p_months_ahead int DEFAULT 6)
RETURNS integer AS $$
DECLARE
    m       date := date_trunc('month', (now() AT TIME ZONE 'UTC')::timestamp)::date;
    last    date := (date_trunc('month', (now() AT TIME ZONE 'UTC')::timestamp)
                     + (p_months_ahead || ' months')::interval)::date;
    created integer := 0;
    pname   text;
BEGIN
    WHILE m <= last LOOP
        pname := 'ledger_entry_' || to_char(m, 'YYYY_MM');
        IF NOT EXISTS (SELECT 1 FROM pg_class WHERE relname = pname) THEN
            EXECUTE format(
                'CREATE TABLE %I PARTITION OF ledger_entry '
                'FOR VALUES FROM (%L) TO (%L)',
                pname, m, (m + interval '1 month')::date);
            created := created + 1;
        END IF;
        m := (m + interval '1 month')::date;
    END LOOP;
    RETURN created;
END;
$$ LANGUAGE plpgsql;

CREATE OR REPLACE FUNCTION ensure_audit_log_partitions(p_months_ahead int DEFAULT 6)
RETURNS integer AS $$
DECLARE
    m       date := date_trunc('month', (now() AT TIME ZONE 'UTC')::timestamp)::date;
    last    date := (date_trunc('month', (now() AT TIME ZONE 'UTC')::timestamp)
                     + (p_months_ahead || ' months')::interval)::date;
    created integer := 0;
    pname   text;
BEGIN
    WHILE m <= last LOOP
        pname := 'audit_log_' || to_char(m, 'YYYY_MM');
        IF NOT EXISTS (SELECT 1 FROM pg_class WHERE relname = pname) THEN
            EXECUTE format(
                'CREATE TABLE %I PARTITION OF audit_log '
                'FOR VALUES FROM (%L) TO (%L)',
                pname, m, (m + interval '1 month')::date);
            created := created + 1;
        END IF;
        m := (m + interval '1 month')::date;
    END LOOP;
    RETURN created;
END;
$$ LANGUAGE plpgsql;

-- ---------------------------------------------------------------------------
-- Reporting rollups (§8.1): one row per UTC day × merchant × rail × currency.
-- Refreshed for a trailing window (status flips can land after creation, so
-- the last N days are always recomputed; backfill older ranges on demand).
-- ---------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS reporting_daily_rollup (
    day                date NOT NULL,
    merchant_id        uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    rail_id            text NOT NULL DEFAULT '(internal)',
    currency           char(3) NOT NULL DEFAULT 'GHS',
    inflow_n           bigint NOT NULL DEFAULT 0,
    inflow_gross_minor bigint NOT NULL DEFAULT 0,
    inflow_fee_minor   bigint NOT NULL DEFAULT 0,
    payout_n           bigint NOT NULL DEFAULT 0,
    payout_gross_minor bigint NOT NULL DEFAULT 0,
    payout_fee_minor   bigint NOT NULL DEFAULT 0,
    refreshed_at       timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (day, merchant_id, rail_id, currency)
);
CREATE INDEX IF NOT EXISTS reporting_rollup_merchant_idx
    ON reporting_daily_rollup (merchant_id, day);

CREATE OR REPLACE FUNCTION refresh_reporting_rollup_range(p_from date, p_to date)
RETURNS bigint AS $$
DECLARE
    n bigint;
BEGIN
    DELETE FROM reporting_daily_rollup WHERE day >= p_from AND day <= p_to;
    INSERT INTO reporting_daily_rollup
        (day, merchant_id, rail_id, currency, inflow_n, inflow_gross_minor,
         inflow_fee_minor, payout_n, payout_gross_minor, payout_fee_minor,
         refreshed_at)
    SELECT (created_at AT TIME ZONE 'UTC')::date,
           merchant_id,
           COALESCE(rail_id, '(internal)'),
           currency,
           count(*) FILTER (WHERE type = 'inflow' AND status = 'succeeded'),
           COALESCE(SUM(amount_minor) FILTER (WHERE type = 'inflow' AND status = 'succeeded'), 0),
           COALESCE(SUM(fee_minor) FILTER (WHERE type = 'inflow' AND status = 'succeeded'), 0),
           count(*) FILTER (WHERE type = 'payout' AND status = 'succeeded'),
           COALESCE(SUM(amount_minor) FILTER (WHERE type = 'payout' AND status = 'succeeded'), 0),
           COALESCE(SUM(fee_minor) FILTER (WHERE type = 'payout' AND status = 'succeeded'), 0),
           now()
    FROM "transaction"
    WHERE created_at >= (p_from::timestamp AT TIME ZONE 'UTC')
      AND created_at <  ((p_to + 1)::timestamp AT TIME ZONE 'UTC')
    GROUP BY 1, 2, 3, 4;
    GET DIAGNOSTICS n = ROW_COUNT;
    RETURN n;
END;
$$ LANGUAGE plpgsql;

CREATE OR REPLACE FUNCTION refresh_reporting_rollup_recent(p_days_back integer DEFAULT 3)
RETURNS bigint AS $$
DECLARE
    d date := (now() AT TIME ZONE 'UTC')::date;
BEGIN
    RETURN refresh_reporting_rollup_range(d - p_days_back, d);
END;
$$ LANGUAGE plpgsql;

-- ---------------------------------------------------------------------------
-- Indexes for unscoped reporting windows + pruning scans.
-- ---------------------------------------------------------------------------
CREATE INDEX IF NOT EXISTS transaction_created_idx
    ON "transaction" (created_at DESC);
CREATE INDEX IF NOT EXISTS webhook_delivery_prune_idx
    ON webhook_delivery (created_at) WHERE status IN ('delivered', 'failed', 'dead');
CREATE INDEX IF NOT EXISTS outbox_published_idx
    ON outbox_event (published_at) WHERE published_at IS NOT NULL;
CREATE INDEX IF NOT EXISTS erp_sync_log_prune_idx
    ON erp_sync_log (created_at);

-- ---------------------------------------------------------------------------
-- Platform configuration: retention horizons for the maintenance tick.
-- ---------------------------------------------------------------------------
INSERT INTO platform_config (key, value_text) VALUES
    ('rollup_refresh_days_back', '3'),
    ('webhook_delivery_retention_days', '90'),
    ('webhook_dead_retention_days', '365'),
    ('outbox_retention_days', '30'),
    ('erp_log_retention_days', '180')
ON CONFLICT (key) DO NOTHING;

-- ---------------------------------------------------------------------------
-- Additional rails (FR-1.4): adapter stubs seeded DISABLED. Enabling a rail
-- requires sandbox validation per docs/OPERATIONS.md — the stubs fail closed
-- (gateway_not_configured, retryable) until then, so core routing never
-- changes. Card acceptance is already covered by the Paystack/Flutterwave
-- adapters; this generic card rail awaits a direct PSP sandbox.
-- ---------------------------------------------------------------------------
INSERT INTO gateway (id, type, name, base_url, credential_ref, currency,
                     capabilities, fee_schedule, limits, timeout_ms, enabled,
                     account_id)
VALUES
    ('vodafone', 'vodafone', 'Vodafone Cash / Telecel (sandbox proof required)',
     'https://sandbox.openapi.telecel.com.gh', 'gateway.vodafone', 'GHS',
     '["collect","payout_wallet","webhook"]'::jsonb, '{"fee_bps":0}'::jsonb, '{}'::jsonb,
     30000, false, 'sandbox'),
    ('airteltigo', 'airteltigo', 'AirtelTigo Money / AT (sandbox proof required)',
     'https://sandbox.api.at.com.gh', 'gateway.airteltigo', 'GHS',
     '["collect","payout_wallet","webhook"]'::jsonb, '{"fee_bps":0}'::jsonb, '{}'::jsonb,
     30000, false, 'sandbox'),
    ('ghipss', 'ghipss', 'GhIPSS Instant Pay (sandbox proof required)',
     'https://sandbox.api.ghipss.com.gh', 'gateway.ghipss', 'GHS',
     '["collect","payout_bank","payout_wallet","webhook"]'::jsonb, '{"fee_bps":0}'::jsonb, '{}'::jsonb,
     30000, false, 'sandbox'),
    ('card_psp', 'card', 'Card PSP (sandbox proof required)',
     'https://sandbox.cardpsp.example', 'gateway.card', 'GHS',
     '["collect","refund","webhook"]'::jsonb, '{"fee_bps":0}'::jsonb, '{}'::jsonb,
     30000, false, 'sandbox')
ON CONFLICT (id) DO NOTHING;

COMMIT;
