-- Rollback for 003_gateway_seeds (development resets only).
-- Dev-reset semantics: transactions/policies referencing seeded rails get
-- their rail reference nulled first so the seed rows can be removed. On a
-- real database this migration must not be run as a casual rollback — it
-- rewrites historical rail references.
BEGIN;
UPDATE "transaction" SET rail_id = NULL
 WHERE rail_id IN ('mtn_momo', 'paystack', 'flutterwave', 'hubtel', 'mock');
UPDATE settlement_policy SET gateway_id = NULL
 WHERE gateway_id IN ('mtn_momo', 'paystack', 'flutterwave', 'hubtel', 'mock');
DELETE FROM gateway WHERE id IN ('mtn_momo', 'paystack', 'flutterwave', 'hubtel', 'mock');
ALTER TABLE gateway DROP COLUMN IF EXISTS account_id;
COMMIT;
