-- Phase 6: settlement engine, reconciliation, audit trail (FR-7, FR-12, FR-13).
--  * transaction gains settlement_state/settled_at: 'pending' = credited to the
--    pending bucket and awaiting batch release; 'released' = moved to available
--    by a settlement batch; 'available' = credited straight to available at
--    inflow time (T+0-like policy); 'none' = not an inflow collection.
--  * settlement_item: per-transaction release record inside a batch. Held items
--    roll forward to later batches with a recorded reason (FR-7.7); at most one
--    'released' item per transaction (partial unique index).
--  * settlement_batch.hold_reason: why a batch was held (e.g. safeguarding).
--  * rail_statement / rail_statement_line: ingested provider statements (FR-7.1)
--    with auto-match outcomes per line (FR-7.2).
--  * reconciliation_break: unmatched / mismatched / missing exceptions with a
--    manual resolution workflow (FR-7.3, FR-7.5).
--  * audit_log: append-only actor trail (FR-13.1); UPDATE/DELETE blocked by
--    trigger so the trail cannot be quietly rewritten.

BEGIN;

ALTER TABLE "transaction"
    ADD COLUMN IF NOT EXISTS settlement_state text NOT NULL DEFAULT 'none'
        CHECK (settlement_state IN ('none','pending','released','available','reversed')),
    ADD COLUMN IF NOT EXISTS settled_at timestamptz;

-- Backfill historical succeeded inflows: those whose settlement due instant
-- had already arrived at posting time were credited straight to available;
-- the rest are sitting in pending awaiting their first release batch.
UPDATE "transaction" SET settlement_state = CASE
        WHEN settlement_due_at IS NULL THEN 'available'
        WHEN settlement_due_at <= created_at + interval '10 seconds' THEN 'available'
        ELSE 'pending'
    END
 WHERE type = 'inflow' AND status = 'succeeded';

CREATE INDEX IF NOT EXISTS transaction_settlement_pending_idx
    ON "transaction" (merchant_id, settlement_due_at, id)
    WHERE settlement_state = 'pending';

ALTER TABLE settlement_batch
    ADD COLUMN IF NOT EXISTS hold_reason text NOT NULL DEFAULT '';

CREATE TABLE IF NOT EXISTS settlement_item (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    batch_id        uuid NOT NULL REFERENCES settlement_batch(id) ON DELETE CASCADE,
    transaction_id  uuid NOT NULL REFERENCES "transaction"(id),
    merchant_id     uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    gross_minor     bigint NOT NULL CHECK (gross_minor >= 0),
    fee_minor       bigint NOT NULL DEFAULT 0 CHECK (fee_minor >= 0),
    net_minor       bigint NOT NULL CHECK (net_minor >= 0),
    status          text NOT NULL CHECK (status IN ('released','held','failed')),
    reason          text NOT NULL DEFAULT '',
    created_at      timestamptz NOT NULL DEFAULT now()
);
CREATE UNIQUE INDEX IF NOT EXISTS settlement_item_released_txn_idx
    ON settlement_item (transaction_id) WHERE status = 'released';
CREATE INDEX IF NOT EXISTS settlement_item_batch_idx
    ON settlement_item (batch_id, created_at);

CREATE TABLE IF NOT EXISTS rail_statement (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    gateway_id      text NOT NULL REFERENCES gateway(id),
    period_start    timestamptz NOT NULL,
    period_end      timestamptz NOT NULL,
    source          text NOT NULL DEFAULT 'api'
                    CHECK (source IN ('api','file','mock')),
    status          text NOT NULL DEFAULT 'ingested'
                    CHECK (status IN ('ingested','matched','partially_matched')),
    line_count      integer NOT NULL DEFAULT 0 CHECK (line_count >= 0),
    matched_count   integer NOT NULL DEFAULT 0 CHECK (matched_count >= 0),
    created_by      text NOT NULL DEFAULT '',  -- platform_user id or 'system'
    content_hash    text NOT NULL DEFAULT '',
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now(),
    CHECK (period_end >= period_start)
);
CREATE INDEX IF NOT EXISTS rail_statement_gateway_idx
    ON rail_statement (gateway_id, period_start DESC);

CREATE TABLE IF NOT EXISTS rail_statement_line (
    id                      uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    statement_id            uuid NOT NULL REFERENCES rail_statement(id) ON DELETE CASCADE,
    gateway_id              text NOT NULL REFERENCES gateway(id),
    external_ref            text NOT NULL,
    kind                    text NOT NULL DEFAULT 'collection'
                            CHECK (kind IN ('collection','payout','topup','fee','other')),
    amount_minor            bigint NOT NULL CHECK (amount_minor >= 0),
    currency                char(3) NOT NULL DEFAULT 'GHS',
    occurred_at             timestamptz,
    matched_transaction_id  uuid REFERENCES "transaction"(id),
    match_status            text NOT NULL DEFAULT 'unmatched'
                            CHECK (match_status IN ('unmatched','matched','mismatched')),
    created_at              timestamptz NOT NULL DEFAULT now(),
    UNIQUE (gateway_id, external_ref)
);
CREATE INDEX IF NOT EXISTS rail_statement_line_statement_idx
    ON rail_statement_line (statement_id, match_status);

CREATE TABLE IF NOT EXISTS reconciliation_break (
    id                uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    gateway_id        text NOT NULL REFERENCES gateway(id),
    break_type        text NOT NULL
                      CHECK (break_type IN ('unmatched_rail_line','amount_mismatch','missing_in_statement')),
    statement_id      uuid REFERENCES rail_statement(id) ON DELETE CASCADE,
    statement_line_id uuid REFERENCES rail_statement_line(id) ON DELETE CASCADE,
    transaction_id    uuid REFERENCES "transaction"(id),
    merchant_id       uuid REFERENCES merchant(id) ON DELETE SET NULL,
    expected_minor    bigint,  -- internal amount (null for unmatched_rail_line)
    actual_minor      bigint,  -- rail amount (null for missing_in_statement)
    currency          char(3) NOT NULL DEFAULT 'GHS',
    status            text NOT NULL DEFAULT 'open'
                      CHECK (status IN ('open','resolved','ignored')),
    resolution_note   text NOT NULL DEFAULT '',
    resolved_by       text NOT NULL DEFAULT '',
    resolved_at       timestamptz,
    created_at        timestamptz NOT NULL DEFAULT now(),
    updated_at        timestamptz NOT NULL DEFAULT now()
);
CREATE UNIQUE INDEX IF NOT EXISTS reconciliation_break_line_idx
    ON reconciliation_break (statement_line_id)
    WHERE statement_line_id IS NOT NULL;
CREATE UNIQUE INDEX IF NOT EXISTS reconciliation_break_missing_idx
    ON reconciliation_break (transaction_id)
    WHERE break_type = 'missing_in_statement' AND transaction_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS reconciliation_break_open_idx
    ON reconciliation_break (gateway_id, status, created_at DESC);
CREATE INDEX IF NOT EXISTS reconciliation_break_merchant_idx
    ON reconciliation_break (merchant_id, status, created_at DESC);

CREATE TABLE IF NOT EXISTS audit_log (
    id            bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    actor_type    text NOT NULL
                  CHECK (actor_type IN ('platform_user','merchant_user','system','gateway','api_key')),
    actor_id      text NOT NULL DEFAULT '',
    actor_email   text NOT NULL DEFAULT '',
    merchant_id   uuid REFERENCES merchant(id) ON DELETE SET NULL,
    action        text NOT NULL,
    entity_type   text NOT NULL DEFAULT '',
    entity_id     text NOT NULL DEFAULT '',
    before_state  jsonb NOT NULL DEFAULT '{}'::jsonb,
    after_state   jsonb NOT NULL DEFAULT '{}'::jsonb,
    ip_address    text NOT NULL DEFAULT '',
    created_at    timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS audit_log_created_idx
    ON audit_log (created_at DESC, id DESC);
CREATE INDEX IF NOT EXISTS audit_log_merchant_idx
    ON audit_log (merchant_id, created_at DESC, id DESC);
CREATE INDEX IF NOT EXISTS audit_log_entity_idx
    ON audit_log (entity_type, entity_id, created_at DESC);
CREATE INDEX IF NOT EXISTS audit_log_action_idx
    ON audit_log (action, created_at DESC);

CREATE OR REPLACE FUNCTION audit_log_immutable() RETURNS trigger AS $$
BEGIN
    RAISE EXCEPTION 'audit_log is append-only: % is not permitted', TG_OP
        USING ERRCODE = 'raise_exception';
END;
$$ LANGUAGE plpgsql;

DROP TRIGGER IF EXISTS audit_log_no_mutate ON audit_log;
CREATE TRIGGER audit_log_no_mutate
    BEFORE UPDATE OR DELETE ON audit_log
    FOR EACH ROW EXECUTE FUNCTION audit_log_immutable();

COMMIT;
