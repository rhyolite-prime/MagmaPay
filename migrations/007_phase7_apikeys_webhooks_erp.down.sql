-- Phase 7 rollback: drop API keys, webhook subscriptions/deliveries and
-- ERP connections/sync logs.
BEGIN;

DROP TABLE IF EXISTS erp_sync_log;
DROP TABLE IF EXISTS erp_connection;
DROP TABLE IF EXISTS webhook_delivery;
DROP TABLE IF EXISTS webhook_subscription;
DROP TABLE IF EXISTS api_key_usage;
DROP TABLE IF EXISTS merchant_api_key;

COMMIT;
