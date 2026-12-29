-- Rollback for 003_gateway_seeds (development resets only).
BEGIN;
DELETE FROM gateway WHERE id IN ('mtn_momo', 'paystack', 'flutterwave', 'hubtel', 'mock');
ALTER TABLE gateway DROP COLUMN IF EXISTS account_id;
COMMIT;
