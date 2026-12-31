-- Down: Phase 6 settlement engine, reconciliation, audit trail.
BEGIN;

DROP TRIGGER IF EXISTS audit_log_no_mutate ON audit_log;
DROP FUNCTION IF EXISTS audit_log_immutable();
DROP INDEX IF EXISTS audit_log_action_idx;
DROP INDEX IF EXISTS audit_log_entity_idx;
DROP INDEX IF EXISTS audit_log_merchant_idx;
DROP INDEX IF EXISTS audit_log_created_idx;
DROP TABLE IF EXISTS audit_log;

DROP INDEX IF EXISTS reconciliation_break_merchant_idx;
DROP INDEX IF EXISTS reconciliation_break_open_idx;
DROP INDEX IF EXISTS reconciliation_break_missing_idx;
DROP INDEX IF EXISTS reconciliation_break_line_idx;
DROP TABLE IF EXISTS reconciliation_break;

DROP INDEX IF EXISTS rail_statement_line_statement_idx;
DROP TABLE IF EXISTS rail_statement_line;

DROP INDEX IF EXISTS rail_statement_gateway_idx;
DROP TABLE IF EXISTS rail_statement;

DROP INDEX IF EXISTS settlement_item_batch_idx;
DROP INDEX IF EXISTS settlement_item_released_txn_idx;
DROP TABLE IF EXISTS settlement_item;

ALTER TABLE settlement_batch DROP COLUMN IF EXISTS hold_reason;

DROP INDEX IF EXISTS transaction_settlement_pending_idx;
ALTER TABLE "transaction" DROP COLUMN IF EXISTS settled_at;
ALTER TABLE "transaction" DROP COLUMN IF EXISTS settlement_state;

COMMIT;
