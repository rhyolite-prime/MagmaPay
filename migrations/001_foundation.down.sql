-- Rollback for 001_foundation (development resets only; never run in prod).
-- The pg_stat_statements extension (if created) is intentionally retained.
BEGIN;
DROP TABLE IF EXISTS ledger_entry CASCADE;        -- includes monthly partitions
DROP TABLE IF EXISTS "transaction" CASCADE;
DROP TABLE IF EXISTS safeguarding_account CASCADE;
DROP TABLE IF EXISTS settlement_batch CASCADE;
DROP TABLE IF EXISTS settlement_policy CASCADE;
DROP TABLE IF EXISTS gateway CASCADE;
DROP TABLE IF EXISTS wallet CASCADE;
DROP TABLE IF EXISTS merchant_user CASCADE;
DROP TABLE IF EXISTS merchant CASCADE;
DROP FUNCTION IF EXISTS set_updated_at();
COMMIT;
