-- Rollback for 004_phase3_inflow (development resets only).
-- NOTE: also removes the seeded default settlement policy row; operator-
-- created policies (merchant/gateway specific) are not touched.
BEGIN;
DELETE FROM settlement_policy
 WHERE merchant_id IS NULL AND gateway_id IS NULL
   AND schedule_type = 'interval' AND interval_minutes = 120 AND hold_minutes = 0;
DROP INDEX IF EXISTS outbox_unpublished_idx;
DROP TABLE IF EXISTS outbox_event;
DROP INDEX IF EXISTS transaction_inflow_pending_idx;
ALTER TABLE "transaction"
    DROP COLUMN IF EXISTS customer_ref,
    DROP COLUMN IF EXISTS payment_instruction,
    DROP COLUMN IF EXISTS failure_code;
COMMIT;
