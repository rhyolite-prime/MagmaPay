-- MagmaPay migration 002_identity_totp_ledger
-- Phase 1: portal identity (merchant + platform users), TOTP 2FA storage
-- (BusinessDesk model, Spec §12.1.1), ledger account chart and the columns
-- the ledger engine needs (transfer wallets, request fingerprint, reversals).
-- Apply after 001_foundation.sql:
--   psql "$DATABASE_URL" -v ON_ERROR_STOP=1 -f migrations/002_identity_totp_ledger.sql

BEGIN;

-- ---------------------------------------------------------------------------
-- Identity: platform users (MagmaPay staff) — merchant_user came from 001.
-- ---------------------------------------------------------------------------
CREATE TABLE platform_user (
    id               uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    email            text NOT NULL UNIQUE,           -- stored lower-cased by the app
    display_name     text NOT NULL DEFAULT '',
    role             text NOT NULL DEFAULT 'operator'
                     CHECK (role IN ('super_admin','operator','compliance','finance_admin')),
    password_hash    text NOT NULL DEFAULT '',       -- pbkdf2_sha256$iters$salt_hex$hash_hex
    status           text NOT NULL DEFAULT 'active'
                     CHECK (status IN ('active','disabled','locked')),
    totp_enrolled_at timestamptz,
    last_login_at    timestamptz,
    created_at       timestamptz NOT NULL DEFAULT now(),
    updated_at       timestamptz NOT NULL DEFAULT now()
);
CREATE TRIGGER platform_user_set_updated_at BEFORE UPDATE ON platform_user
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

-- Local-development seed ONLY. Password: Admin12345! (see README.md — rotate
-- or disable this account in every real environment; never reuse it.)
INSERT INTO platform_user (email, display_name, role, password_hash, status)
VALUES ('admin@magmapay.local', 'Local Super Admin', 'super_admin',
        'pbkdf2_sha256$210000$a34cd987c8d27135ac5043a498dc6c71$e157c9949e33921425aa5f88be48b301f7146c17bd0a84bba6f3e5350eea6b0b',
        'active')
ON CONFLICT (email) DO NOTHING;

-- Merchant users gain password credentials (created via onboarding API).
ALTER TABLE merchant_user
    ADD COLUMN password_hash text NOT NULL DEFAULT '';

-- ---------------------------------------------------------------------------
-- TOTP 2FA storage (adapted from BusinessDesk 004_tenant_totp.sql, keyed by
-- subject_type/subject_id so merchant and platform users share the model).
-- Secrets are AES-256-GCM ciphertext (AAD binds subject+merchant); only
-- SHA-256 challenge hashes are persisted. See Spec §12.1.1.
-- ---------------------------------------------------------------------------
CREATE TABLE user_totp_credential (
    subject_type     text NOT NULL CHECK (subject_type IN ('merchant_user','platform_user')),
    subject_id       uuid NOT NULL,
    merchant_id      uuid REFERENCES merchant(id) ON DELETE CASCADE,  -- null for platform
    encrypted_secret text NOT NULL,
    last_counter     bigint NOT NULL DEFAULT -1 CHECK (last_counter >= -1),
    enrolled_at      timestamptz NOT NULL DEFAULT now(),
    updated_at       timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (subject_type, subject_id)
);
CREATE TRIGGER user_totp_credential_set_updated_at BEFORE UPDATE ON user_totp_credential
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

CREATE TABLE user_totp_challenge (
    token_hash           char(64) PRIMARY KEY,       -- SHA-256 hex of the opaque challenge token
    subject_type         text NOT NULL CHECK (subject_type IN ('merchant_user','platform_user')),
    subject_id           uuid NOT NULL,
    merchant_id          uuid REFERENCES merchant(id) ON DELETE CASCADE,
    encrypted_secret     text NOT NULL,              -- pending enrollment secret, or copy of credential
    enrolling            boolean NOT NULL,
    password_fingerprint char(64) NOT NULL,          -- SHA-256 hex of the password hash at begin()
    attempts             integer NOT NULL DEFAULT 0 CHECK (attempts BETWEEN 0 AND 5),
    expires_at           timestamptz NOT NULL DEFAULT (now() + interval '5 minutes'),
    consumed_at          timestamptz,
    created_at           timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX user_totp_challenge_expiry_idx ON user_totp_challenge (expires_at);
CREATE INDEX user_totp_challenge_subject_idx
    ON user_totp_challenge (subject_type, subject_id, created_at DESC);

CREATE TABLE user_totp_rate_limit (
    subject_type text NOT NULL CHECK (subject_type IN ('merchant_user','platform_user')),
    subject_id   uuid NOT NULL,
    purpose      text NOT NULL CHECK (purpose IN ('begin','verify')),
    window_start timestamptz NOT NULL DEFAULT now(),
    attempts     integer NOT NULL DEFAULT 1,
    updated_at   timestamptz NOT NULL DEFAULT now(),
    PRIMARY KEY (subject_type, subject_id, purpose)
);
CREATE TRIGGER user_totp_rate_limit_set_updated_at BEFORE UPDATE ON user_totp_rate_limit
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

-- ---------------------------------------------------------------------------
-- Ledger chart of accounts + engine columns (FR-3.8)
-- ---------------------------------------------------------------------------
CREATE TABLE ledger_account (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    code            text NOT NULL UNIQUE,
    name            text NOT NULL,
    account_type    text NOT NULL
                    CHECK (account_type IN ('asset','liability','income','expense','equity')),
    wallet_id       uuid REFERENCES wallet(id) ON DELETE CASCADE,     -- set on per-wallet accounts
    merchant_id     uuid REFERENCES merchant(id) ON DELETE CASCADE,   -- set on per-merchant accounts
    currency        char(3) NOT NULL DEFAULT 'GHS',
    status          text NOT NULL DEFAULT 'active' CHECK (status IN ('active','suspended','closed')),
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now()
);
CREATE TRIGGER ledger_account_set_updated_at BEFORE UPDATE ON ledger_account
    FOR EACH ROW EXECUTE FUNCTION set_updated_at();

INSERT INTO ledger_account (code, name, account_type) VALUES
    ('customer_wallet',   'Customer wallet liabilities',        'liability'),
    ('safeguarding_pool', 'Safeguarded customer funds (pool)',  'asset'),
    ('rail_float',        'Rail operating float',               'asset'),
    ('clearing_internal', 'Internal transfer clearing',         'liability'),
    ('fee_income',        'Platform fee income',                'income'),
    ('suspense',          'Suspense / unmatched items',         'liability')
ON CONFLICT (code) DO NOTHING;

-- Platform-account postings (fees, float, safeguarding) have no wallet line.
ALTER TABLE ledger_entry ALTER COLUMN wallet_id DROP NOT NULL;
COMMENT ON COLUMN ledger_entry.wallet_id IS 'Null for platform-account lines (fees/float/safeguarding).';

ALTER TABLE "transaction"
    ADD COLUMN from_wallet_id uuid REFERENCES wallet(id),
    ADD COLUMN to_wallet_id   uuid REFERENCES wallet(id),
    ADD COLUMN request_hash   text,                 -- SHA-256 of the canonical mutating request (idempotency fingerprint)
    ADD COLUMN reverses_transaction_id uuid REFERENCES "transaction"(id);
CREATE INDEX transaction_reverses_idx
    ON "transaction" (reverses_transaction_id) WHERE reverses_transaction_id IS NOT NULL;
CREATE INDEX transaction_from_wallet_idx
    ON "transaction" (from_wallet_id, created_at DESC) WHERE from_wallet_id IS NOT NULL;

COMMIT;
