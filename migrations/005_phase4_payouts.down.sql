-- Rollback for 005_phase4_payouts (development resets only).
BEGIN;
DELETE FROM safeguarding_account
 WHERE bank_ref IN ('rail-float-mtn_momo', 'rail-float-paystack',
                    'rail-float-flutterwave', 'rail-float-hubtel');
DROP INDEX IF EXISTS transaction_payout_pending_idx;
DROP INDEX IF EXISTS transaction_payout_batch_idx;
ALTER TABLE "transaction"
    DROP COLUMN IF EXISTS payout_batch_id,
    DROP COLUMN IF EXISTS beneficiary_id,
    DROP COLUMN IF EXISTS destination_type,
    DROP COLUMN IF EXISTS destination_ref,
    DROP COLUMN IF EXISTS destination_network,
    DROP COLUMN IF EXISTS destination_bank_code,
    DROP COLUMN IF EXISTS beneficiary_name,
    DROP COLUMN IF EXISTS payout_attempts;
DROP TABLE IF EXISTS payout_batch;
DROP TABLE IF EXISTS merchant_limit;
DROP TABLE IF EXISTS beneficiary;
COMMIT;
