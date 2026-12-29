-- Rollback for 002_identity_totp_ledger (development resets only).
BEGIN;
ALTER TABLE "transaction"
    DROP COLUMN IF EXISTS from_wallet_id,
    DROP COLUMN IF EXISTS to_wallet_id,
    DROP COLUMN IF EXISTS request_hash,
    DROP COLUMN IF EXISTS reverses_transaction_id;
-- NOTE: ledger_entry.wallet_id stays nullable after rollback. Platform-
-- account lines (fees/float/safeguarding) legitimately have no wallet, so
-- re-imposing NOT NULL would fail on any post-Phase-1 data. Relaxing the
-- constraint further is harmless; the 001 NOT NULL is not restored.
DROP TABLE IF EXISTS ledger_account CASCADE;
DROP TABLE IF EXISTS user_totp_rate_limit CASCADE;
DROP TABLE IF EXISTS user_totp_challenge CASCADE;
DROP TABLE IF EXISTS user_totp_credential CASCADE;
ALTER TABLE merchant_user DROP COLUMN IF EXISTS password_hash;
DROP TABLE IF EXISTS platform_user CASCADE;
COMMIT;
