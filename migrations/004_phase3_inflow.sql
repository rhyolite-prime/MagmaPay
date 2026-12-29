-- Phase 3: inflow payments + webhook outcomes.
--  * transaction gains customer reference, rail instruction (checkout URL /
--    MoMo prompt text) and a failure code for support/reconciliation.
--  * outbox_event: transactional outbox for domain events emitted from the
--    same DB transaction as the state change (payment.succeeded etc.).
--    Phase 7 publishers drain it to merchant webhooks/notifications.
--  * Default settlement policy: rolling 2-hour interval (spec example),
--    merchant/gateway overridable rows take precedence.
--  * Partial index for the pending-expiry sweep.
BEGIN;

ALTER TABLE "transaction"
    ADD COLUMN IF NOT EXISTS customer_ref text,
    ADD COLUMN IF NOT EXISTS payment_instruction text,
    ADD COLUMN IF NOT EXISTS failure_code text;

CREATE INDEX IF NOT EXISTS transaction_inflow_pending_idx
    ON "transaction" (created_at) WHERE type = 'inflow' AND status = 'pending';

CREATE TABLE IF NOT EXISTS outbox_event (
    id             uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id    uuid REFERENCES merchant(id) ON DELETE CASCADE,
    aggregate_type text NOT NULL DEFAULT 'transaction',
    aggregate_id   uuid NOT NULL,
    event_type     text NOT NULL,              -- payment.succeeded | payment.failed | payment.expired
    rail_id        text REFERENCES gateway(id),
    external_ref   text,
    dedupe_key     text NOT NULL UNIQUE,       -- e.g. 'payment.succeeded:<txn uuid>'
    payload        jsonb NOT NULL DEFAULT '{}'::jsonb,
    created_at     timestamptz NOT NULL DEFAULT now(),
    published_at   timestamptz                 -- null until Phase 7 publisher drains
);
CREATE INDEX IF NOT EXISTS outbox_unpublished_idx
    ON outbox_event (created_at) WHERE published_at IS NULL;

INSERT INTO settlement_policy (merchant_id, gateway_id, schedule_type,
                               interval_minutes, hold_minutes, timezone, enabled)
SELECT NULL, NULL, 'interval', 120, 0, 'Africa/Accra', true
WHERE NOT EXISTS (
    SELECT 1 FROM settlement_policy
    WHERE merchant_id IS NULL AND gateway_id IS NULL AND schedule_type = 'interval'
);

COMMIT;
