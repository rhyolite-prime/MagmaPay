-- Phase 4: payouts, beneficiaries, merchant limits, rail float accounts.
--  * beneficiary: merchant-scoped saved destinations (FR-5.2).
--  * merchant_limit: per-merchant payout/transfer limits (FR-5.3, FR-6.4);
--    rail_id null = all rails. Null limit column = unlimited.
--  * payout_batch: bulk payout grouping (FR-5.7); per-row status lives on
--    the transaction rows via payout_batch_id.
--  * transaction gains payout destination snapshot columns (worker needs
--    them after dispatch) + attempt counter for retry bounding.
--  * safeguarding_account seeds: one rail_float operating account per
--    seeded rail (distinct from the safeguarding customer pool, FR-3.4).
--    The payout float gate activates for rails that have a row here;
--    seed balances are dev placeholders — treasury must fund real floats.
BEGIN;

CREATE TABLE IF NOT EXISTS beneficiary (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id     uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    name            text NOT NULL,
    type            text NOT NULL CHECK (type IN ('bank','wallet','internal')),
    destination_ref text NOT NULL,   -- account no / normalized MSISDN / receiver merchant_code
    network         text NOT NULL DEFAULT '',   -- mtn|vodafone|airteltigo (wallet)
    bank_code       text NOT NULL DEFAULT '',   -- provider bank code (bank)
    alias           text NOT NULL DEFAULT '',
    status          text NOT NULL DEFAULT 'active' CHECK (status IN ('active','disabled')),
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now(),
    UNIQUE (merchant_id, type, destination_ref)
);
CREATE INDEX IF NOT EXISTS beneficiary_merchant_idx
    ON beneficiary (merchant_id, created_at DESC);

CREATE TABLE IF NOT EXISTS merchant_limit (
    id                uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id       uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    rail_id           text REFERENCES gateway(id),  -- null = all rails
    kind              text NOT NULL CHECK (kind IN ('payout','transfer')),
    daily_limit_minor bigint CHECK (daily_limit_minor IS NULL OR daily_limit_minor >= 0),
    per_txn_max_minor bigint CHECK (per_txn_max_minor IS NULL OR per_txn_max_minor >= 0),
    created_at        timestamptz NOT NULL DEFAULT now(),
    updated_at        timestamptz NOT NULL DEFAULT now()
);
CREATE UNIQUE INDEX IF NOT EXISTS merchant_limit_unique_idx
    ON merchant_limit (merchant_id, COALESCE(rail_id, ''), kind);

CREATE TABLE IF NOT EXISTS payout_batch (
    id          uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    merchant_id uuid NOT NULL REFERENCES merchant(id) ON DELETE CASCADE,
    total_count integer NOT NULL DEFAULT 0 CHECK (total_count >= 0),
    created_at  timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS payout_batch_merchant_idx
    ON payout_batch (merchant_id, created_at DESC);

ALTER TABLE "transaction"
    ADD COLUMN IF NOT EXISTS payout_batch_id uuid REFERENCES payout_batch(id),
    ADD COLUMN IF NOT EXISTS beneficiary_id uuid REFERENCES beneficiary(id),
    ADD COLUMN IF NOT EXISTS destination_type text,
    ADD COLUMN IF NOT EXISTS destination_ref text,
    ADD COLUMN IF NOT EXISTS destination_network text,
    ADD COLUMN IF NOT EXISTS destination_bank_code text,
    ADD COLUMN IF NOT EXISTS beneficiary_name text,
    ADD COLUMN IF NOT EXISTS payout_attempts integer NOT NULL DEFAULT 0;

CREATE INDEX IF NOT EXISTS transaction_payout_batch_idx
    ON "transaction" (payout_batch_id) WHERE payout_batch_id IS NOT NULL;
CREATE INDEX IF NOT EXISTS transaction_payout_pending_idx
    ON "transaction" (created_at) WHERE type = 'payout' AND status = 'pending';

-- Rail operating float accounts (FR-3.4): distinct from safeguarding pool.
INSERT INTO safeguarding_account (bank_ref, account_type, currency,
                                  ledger_account_code, balance_minor,
                                  threshold_minor, status)
VALUES
    ('rail-float-mtn_momo', 'rail_float', 'GHS', 'rail_float', 100000000, 10000000, 'active'),
    ('rail-float-paystack', 'rail_float', 'GHS', 'rail_float', 100000000, 10000000, 'active'),
    ('rail-float-flutterwave', 'rail_float', 'GHS', 'rail_float', 0, 10000000, 'active'),
    ('rail-float-hubtel', 'rail_float', 'GHS', 'rail_float', 0, 10000000, 'active')
ON CONFLICT (bank_ref) DO NOTHING;

COMMIT;
