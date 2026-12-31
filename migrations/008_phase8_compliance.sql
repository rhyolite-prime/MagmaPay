-- Phase 8: Compliance, security hardening & observability (FR-16, FR-13, §12/13)
--  * merchant_kyc_document: KYC document lifecycle (FR-2.3). `document_ref`
--    points at the external document store — document bytes are never held
--    in this database (data minimisation, FR-16.6).
--  * sanctions_entry + compliance_screening_result: sanctions/PEP screening
--    (FR-16.2) applied at merchant onboarding and on payouts.
--  * monitoring_rule + compliance_alert: transaction-monitoring rules and
--    the alerts/cases they raise (FR-16.3). Screening hits also land here.
--  * sar_case: SAR/STR case management + FIU export (FR-16.4).
--  * regulatory_return_definition + regulatory_return: versioned BoG return
--    definitions with preparer/checker approval, immutable snapshots and
--    checksums, submission acknowledgement log (FR-16.5). Definitions are
--    configuration obtained at licensing — the two seeded rows are examples.
--  * platform_config: operational thresholds (step-up payout threshold,
--    audit retention window).
--  * session_version on both user tables: JWTs carry an `sv` claim;
--    password change / TOTP reset increments it, revoking older sessions
--    (Phase 8 decision — supersedes the BusinessDesk v1 "not revoked" model).
--  * audit_log.retention_scrubbed_at + GUC-gated scrub path in the
--    immutability trigger (retention/erasure only; DELETE still always
--    raises, ordinary UPDATEs still raise).

BEGIN;

-- ---------------------------------------------------------------------------
-- KYC documents (FR-2.3)
-- ---------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS merchant_kyc_document (
    id            uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id   uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    doc_type      text NOT NULL
                  CHECK (doc_type IN ('national_id','passport',
                                      'business_registration','tax_certificate',
                                      'proof_of_address','director_id',
                                      'beneficial_owner_id','other')),
    document_ref  text NOT NULL,             -- external doc-store reference
    status        text NOT NULL DEFAULT 'pending'
                  CHECK (status IN ('pending','approved','rejected')),
    reviewed_by   uuid,
    reviewed_at   timestamptz,
    review_note   text NOT NULL DEFAULT '',
    submitted_by  uuid,
    created_at    timestamptz NOT NULL DEFAULT now(),
    updated_at    timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS merchant_kyc_document_merchant_idx
    ON merchant_kyc_document (merchant_id, created_at);
CREATE TRIGGER merchant_kyc_document_set_updated_at
    BEFORE UPDATE ON merchant_kyc_document
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

-- ---------------------------------------------------------------------------
-- Sanctions / PEP lists + screening results (FR-16.2)
-- ---------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS sanctions_entry (
    id          uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    source      text NOT NULL,               -- OFAC|UN|EU|LOCAL|TEST|PEP* (PEP* = politically exposed)
    entry_type  text NOT NULL DEFAULT 'individual'
                CHECK (entry_type IN ('individual','entity')),
    name        text NOT NULL,
    aliases     text NOT NULL DEFAULT '',    -- comma-separated alternate names
    country     text NOT NULL DEFAULT '',
    active      boolean NOT NULL DEFAULT true,
    created_at  timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS sanctions_entry_active_idx
    ON sanctions_entry (active);

CREATE TABLE IF NOT EXISTS compliance_screening_result (
    id            uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id   uuid REFERENCES merchant(id) ON DELETE SET NULL,
    subject_kind  text NOT NULL
                  CHECK (subject_kind IN ('merchant','beneficiary_name','payout_dest')),
    subject_ref   text NOT NULL DEFAULT '',  -- the name that was screened
    subject_id    text NOT NULL DEFAULT '',  -- merchant/payout id when known
    entry_id      uuid REFERENCES sanctions_entry(id) ON DELETE SET NULL,
    list_source   text NOT NULL DEFAULT '',
    matched_name  text NOT NULL DEFAULT '',
    match_kind    text NOT NULL DEFAULT '',  -- sanctions|pep
    score_bps     integer NOT NULL DEFAULT 0,
    decision      text NOT NULL
                  CHECK (decision IN ('clear','flagged','blocked')),
    created_at    timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS screening_result_merchant_idx
    ON compliance_screening_result (merchant_id, created_at DESC);

-- Dev/test seed list — fictional names, replaced by real list feeds in
-- production (licensing/operations input). PEP* sources flag, others block.
INSERT INTO sanctions_entry (source, entry_type, name, aliases, country) VALUES
    ('TEST', 'individual', 'Ivan Sergeyevich Volkov', 'Ivan Volkov,Ivan S Volkov', ''),
    ('TEST', 'entity', 'Shadow Freight Trading LLC', 'Shadow Freight Trading', ''),
    ('PEP-GH', 'individual', 'Prosperity Mensah', '', 'GH')
ON CONFLICT DO NOTHING;

-- ---------------------------------------------------------------------------
-- Transaction-monitoring rules + compliance alerts/cases (FR-16.3)
-- ---------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS monitoring_rule (
    code              text PRIMARY KEY,
    name              text NOT NULL,
    description       text NOT NULL DEFAULT '',
    metric            text NOT NULL
                      CHECK (metric IN ('txn_count','txn_sum','single_amount','structuring')),
    window_seconds    integer NOT NULL DEFAULT 3600,
    threshold_count   bigint,
    threshold_minor   bigint,
    max_single_minor  bigint,                -- structuring: each txn below this
    severity          text NOT NULL DEFAULT 'medium'
                      CHECK (severity IN ('low','medium','high','critical')),
    enabled           boolean NOT NULL DEFAULT true,
    updated_at        timestamptz NOT NULL DEFAULT now()
);

INSERT INTO monitoring_rule
    (code, name, description, metric, window_seconds, threshold_count, threshold_minor, max_single_minor, severity)
VALUES
    ('velocity_count_1h', 'Transaction velocity (count)',
     'More than N transactions (inflows + payouts) within one hour for a merchant.',
     'txn_count', 3600, 100, NULL, NULL, 'high'),
    ('velocity_sum_1h', 'Transaction velocity (value)',
     'More than X minor units moved within one hour for a merchant.',
     'txn_sum', 3600, NULL, 100000000, NULL, 'high'),
    ('large_single_txn', 'Large single transaction',
     'A single successful transaction at or above X minor units.',
     'single_amount', 3600, NULL, 50000000, NULL, 'medium'),
    ('structuring_15m', 'Possible structuring',
     'At least N transactions in 15 minutes, each just below the large-txn level, summing to at least the threshold.',
     'structuring', 900, 8, 5000000, 1000000, 'critical')
ON CONFLICT (code) DO NOTHING;

CREATE TABLE IF NOT EXISTS compliance_alert (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id     uuid REFERENCES merchant(id) ON DELETE SET NULL,
    rule_code       text NOT NULL,           -- monitoring rule, SCREENING, or manual
    severity        text NOT NULL DEFAULT 'medium'
                    CHECK (severity IN ('low','medium','high','critical')),
    status          text NOT NULL DEFAULT 'open'
                    CHECK (status IN ('open','acknowledged','escalated','closed')),
    subject_type    text NOT NULL DEFAULT '',  -- transaction|merchant|payout|screening
    subject_id      text NOT NULL DEFAULT '',
    summary         text NOT NULL DEFAULT '',
    details         jsonb NOT NULL DEFAULT '{}'::jsonb,
    dedupe_key      text NOT NULL DEFAULT '',  -- one open alert per key (partial unique below)
    assigned_to     uuid,
    resolution_note text NOT NULL DEFAULT '',
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now(),
    resolved_at     timestamptz
);
CREATE UNIQUE INDEX IF NOT EXISTS compliance_alert_dedupe_open_idx
    ON compliance_alert (dedupe_key) WHERE dedupe_key <> '' AND status = 'open';
CREATE INDEX IF NOT EXISTS compliance_alert_merchant_idx
    ON compliance_alert (merchant_id, created_at DESC);
CREATE INDEX IF NOT EXISTS compliance_alert_status_idx
    ON compliance_alert (status, severity, created_at DESC);
CREATE TRIGGER compliance_alert_set_updated_at
    BEFORE UPDATE ON compliance_alert
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

-- ---------------------------------------------------------------------------
-- SAR/STR cases (FR-16.4)
-- ---------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS sar_case (
    id             uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    alert_id       uuid REFERENCES compliance_alert(id) ON DELETE SET NULL,
    merchant_id    uuid REFERENCES merchant(id) ON DELETE SET NULL,
    subject_name   text NOT NULL DEFAULT '',
    subject_ref    text NOT NULL DEFAULT '',
    narrative      text NOT NULL DEFAULT '',
    status         text NOT NULL DEFAULT 'draft'
                   CHECK (status IN ('draft','approved','filed','rejected')),
    fiu_reference  text NOT NULL DEFAULT '',
    filed_at       timestamptz,
    export_count   integer NOT NULL DEFAULT 0,
    last_export_hash text NOT NULL DEFAULT '',
    created_by     uuid,
    created_at     timestamptz NOT NULL DEFAULT now(),
    updated_at     timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS sar_case_status_idx ON sar_case (status, created_at DESC);
CREATE TRIGGER sar_case_set_updated_at
    BEFORE UPDATE ON sar_case
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

-- ---------------------------------------------------------------------------
-- BoG regulatory returns (FR-16.5)
-- ---------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS regulatory_return_definition (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    code            text NOT NULL,
    version         integer NOT NULL DEFAULT 1,
    name            text NOT NULL,
    recipient       text NOT NULL DEFAULT '',
    format          text NOT NULL DEFAULT 'json' CHECK (format IN ('json','csv')),
    cadence         text NOT NULL
                    CHECK (cadence IN ('daily','weekly','monthly','quarterly','annual')),
    due_rule        jsonb NOT NULL DEFAULT '{}'::jsonb,   -- e.g. {"day_of_month":10} | {"days_after_period_end":3} | {"weekday":1,"days_after_period_end":2}
    field_mappings  jsonb NOT NULL DEFAULT '{}'::jsonb,   -- logical field -> snapshot key renames
    active          boolean NOT NULL DEFAULT true,
    created_at      timestamptz NOT NULL DEFAULT now(),
    UNIQUE (code, version)
);

CREATE TABLE IF NOT EXISTS regulatory_return (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    definition_id       uuid NOT NULL REFERENCES regulatory_return_definition(id),
    period_start        date NOT NULL,
    period_end          date NOT NULL,
    due_at              timestamptz NOT NULL,
    status              text NOT NULL DEFAULT 'draft'
                        CHECK (status IN ('draft','prepared','checked','submitted','acknowledged','rejected')),
    snapshot            jsonb,                -- immutable once prepared; null while draft
    checksum            text NOT NULL DEFAULT '',  -- SHA-256 hex of canonical snapshot
    prepared_by         uuid,
    prepared_at         timestamptz,
    checked_by          uuid,
    checked_at          timestamptz,
    submitted_by        uuid,
    submitted_at        timestamptz,
    acknowledgement_ref text NOT NULL DEFAULT '',
    acknowledged_at     timestamptz,
    submission_note     text NOT NULL DEFAULT '',
    created_at          timestamptz NOT NULL DEFAULT now(),
    updated_at          timestamptz NOT NULL DEFAULT now(),
    UNIQUE (definition_id, period_start, period_end)
);
CREATE INDEX IF NOT EXISTS regulatory_return_due_idx
    ON regulatory_return (status, due_at);
CREATE TRIGGER regulatory_return_set_updated_at
    BEFORE UPDATE ON regulatory_return
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

-- Example definitions only — real templates/deadlines come from BoG
-- licensing materials and must be loaded as versioned configuration.
INSERT INTO regulatory_return_definition (code, version, name, recipient, format, cadence, due_rule, field_mappings)
VALUES
    ('BOG-PAY-001', 1, 'Monthly payment transactions return (example)',
     'Bank of Ghana — Payment Systems Department (example; confirm at licensing)',
     'json', 'monthly', '{"day_of_month": 10}'::jsonb, '{}'::jsonb),
    ('BOG-LIQ-001', 1, 'Daily safeguarding liquidity return (example)',
     'Bank of Ghana — Payment Systems Department (example; confirm at licensing)',
     'json', 'daily', '{"days_after_period_end": 1}'::jsonb, '{}'::jsonb)
ON CONFLICT (code, version) DO NOTHING;

-- ---------------------------------------------------------------------------
-- Platform configuration (thresholds used by step-up + retention jobs)
-- ---------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS platform_config (
    key         text PRIMARY KEY,
    value_text  text NOT NULL DEFAULT '',
    updated_by  uuid,
    updated_at  timestamptz NOT NULL DEFAULT now()
);
CREATE TRIGGER platform_config_set_updated_at
    BEFORE UPDATE ON platform_config
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

INSERT INTO platform_config (key, value_text) VALUES
    ('payout_stepup_threshold_minor', '5000000'),  -- 50,000.00 GHS
    ('audit_retention_days', '1825')               -- 5 years (FR-16.7)
ON CONFLICT (key) DO NOTHING;

-- ---------------------------------------------------------------------------
-- Session versions (JWT revocation hardening, §12.1.1 decision)
-- ---------------------------------------------------------------------------
ALTER TABLE merchant_user
    ADD COLUMN IF NOT EXISTS session_version integer NOT NULL DEFAULT 0;
ALTER TABLE platform_user
    ADD COLUMN IF NOT EXISTS session_version integer NOT NULL DEFAULT 0;

-- ---------------------------------------------------------------------------
-- Audit retention: scrub-only UPDATE path gated by a transaction-local GUC.
-- Ordinary UPDATE/DELETE still raise; the retention job sets
-- `magmapay.audit_retention='on'` inside its transaction and the trigger
-- forces the scrubbed shape regardless of what the statement asked for.
-- ---------------------------------------------------------------------------
ALTER TABLE audit_log
    ADD COLUMN IF NOT EXISTS retention_scrubbed_at timestamptz;

CREATE OR REPLACE FUNCTION audit_log_immutable() RETURNS trigger AS $$
BEGIN
    IF TG_OP = 'UPDATE'
       AND current_setting('magmapay.audit_retention', true) = 'on' THEN
        NEW.before_state := '{}'::jsonb;
        NEW.after_state := '{}'::jsonb;
        NEW.actor_email := 'scrubbed';
        NEW.retention_scrubbed_at := now();
        RETURN NEW;
    END IF;
    RAISE EXCEPTION 'audit_log is append-only: % is not permitted', TG_OP
        USING ERRCODE = 'raise_exception';
END;
$$ LANGUAGE plpgsql;

-- ---------------------------------------------------------------------------
-- Dev seed: second platform user (compliance/checker role) for maker-checker
-- flows. Password: CheckerPass123! — rotate/disable outside local dev.
-- ---------------------------------------------------------------------------
INSERT INTO platform_user (email, display_name, role, password_hash, status)
VALUES ('checker@magmapay.local', 'Local Compliance Checker', 'compliance',
        'pbkdf2_sha256$210000$b41d8cd98f00b204e9800998ecf8427e$5d6250bee8e7dfe8db45cf1502a13af0984cdfd2daba659b6e5e184fd884cfbd',
        'active')
ON CONFLICT (email) DO NOTHING;

COMMIT;
