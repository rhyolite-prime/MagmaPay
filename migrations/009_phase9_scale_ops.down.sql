-- Phase 9 down migration: reverse 009_phase9_scale_ops.sql (dev parity).
BEGIN;

DELETE FROM gateway
 WHERE id IN ('vodafone', 'airteltigo', 'ghipss', 'card_psp');

DELETE FROM platform_config
 WHERE key IN ('rollup_refresh_days_back', 'webhook_delivery_retention_days',
               'webhook_dead_retention_days', 'outbox_retention_days',
               'erp_log_retention_days');

DROP INDEX IF EXISTS erp_sync_log_prune_idx;
DROP INDEX IF EXISTS outbox_published_idx;
DROP INDEX IF EXISTS webhook_delivery_prune_idx;
DROP INDEX IF EXISTS transaction_created_idx;

DROP FUNCTION IF EXISTS refresh_reporting_rollup_recent(integer);
DROP FUNCTION IF EXISTS refresh_reporting_rollup_range(date, date);
DROP TABLE IF EXISTS reporting_daily_rollup;

DROP FUNCTION IF EXISTS ensure_audit_log_partitions(integer);
DROP FUNCTION IF EXISTS ensure_ledger_entry_partitions(integer);

-- audit_log back to a plain table (copy rows out of the partitions).
DROP TRIGGER IF EXISTS audit_log_no_mutate ON audit_log;
CREATE TABLE audit_log_plain (
    id                    bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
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
    retention_scrubbed_at timestamptz
);
INSERT INTO audit_log_plain (id, actor_type, actor_id, actor_email, merchant_id,
    action, entity_type, entity_id, before_state, after_state, ip_address,
    created_at, retention_scrubbed_at)
OVERRIDING SYSTEM VALUE
SELECT id, actor_type, actor_id, actor_email, merchant_id, action, entity_type,
       entity_id, before_state, after_state, ip_address, created_at,
       retention_scrubbed_at
FROM audit_log;
DROP TABLE audit_log;
ALTER TABLE audit_log_plain RENAME TO audit_log;
SELECT setval(pg_get_serial_sequence('audit_log', 'id'),
              COALESCE((SELECT MAX(id) FROM audit_log), 1), true);
CREATE INDEX audit_log_created_idx ON audit_log (created_at DESC, id DESC);
CREATE INDEX audit_log_merchant_idx ON audit_log (merchant_id, created_at DESC, id DESC);
CREATE INDEX audit_log_entity_idx ON audit_log (entity_type, entity_id, created_at DESC);
CREATE INDEX audit_log_action_idx ON audit_log (action, created_at DESC);
CREATE TRIGGER audit_log_no_mutate
    BEFORE UPDATE OR DELETE ON audit_log
    FOR EACH ROW EXECUTE FUNCTION audit_log_immutable();

COMMIT;
