-- Rollback for 008_phase8_compliance.sql (dev only; reversing loses the
-- compliance tables' contents).

BEGIN;

DELETE FROM platform_user WHERE email = 'checker@magmapay.local';

CREATE OR REPLACE FUNCTION audit_log_immutable() RETURNS trigger AS $$
BEGIN
    RAISE EXCEPTION 'audit_log is append-only: % is not permitted', TG_OP
        USING ERRCODE = 'raise_exception';
END;
$$ LANGUAGE plpgsql;

ALTER TABLE audit_log DROP COLUMN IF EXISTS retention_scrubbed_at;
ALTER TABLE merchant_user DROP COLUMN IF EXISTS session_version;
ALTER TABLE platform_user DROP COLUMN IF EXISTS session_version;

DROP TABLE IF EXISTS platform_config;
DROP TABLE IF EXISTS regulatory_return;
DROP TABLE IF EXISTS regulatory_return_definition;
DROP TABLE IF EXISTS sar_case;
DROP TABLE IF EXISTS compliance_alert;
DROP TABLE IF EXISTS monitoring_rule;
DROP TABLE IF EXISTS compliance_screening_result;
DROP TABLE IF EXISTS sanctions_entry;
DROP TABLE IF EXISTS merchant_kyc_document;

COMMIT;
