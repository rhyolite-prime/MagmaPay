-- Phase 2: gateway registry seed rows (FR-1.1) + provider account column.
-- Credentials are referenced via credential_ref and resolved from the secret
-- store at adapter configure() time (Phase 2: MAGMAPAY_SECRET_<REF> env vars).
-- enabled=false rows are registered (visible in /v1/gateways) but never
-- routed to until credentials exist and an operator enables them.
BEGIN;

ALTER TABLE gateway
    ADD COLUMN IF NOT EXISTS account_id text NOT NULL DEFAULT '';
-- account_id carries the provider sub-account/environment where the rail
-- needs one: Hubtel merchant account number, MTN target environment
-- (e.g. 'mtn-ghana'). Empty = adapter default.

INSERT INTO gateway (id, type, name, base_url, credential_ref, currency,
                     capabilities, fee_schedule, limits, timeout_ms, enabled,
                     account_id)
VALUES
    ('mtn_momo', 'mtn_momo', 'MTN Mobile Money (Collection)',
     'https://proxy.momoapi.mtn.com', 'gateway.mtn.collection', 'GHS',
     '["collect","webhook"]'::jsonb, '{"fee_bps":150}'::jsonb, '{}'::jsonb,
     30000, true, 'mtn-ghana'),
    ('paystack', 'paystack', 'Paystack',
     'https://api.paystack.co', 'gateway.paystack', 'GHS',
     '["collect","payout_wallet","payout_bank","refund","webhook"]'::jsonb,
     '{"fee_bps":180}'::jsonb, '{}'::jsonb, 30000, true, ''),
    ('flutterwave', 'flutterwave', 'Flutterwave',
     'https://api.flutterwave.com/v3', 'gateway.flutterwave', 'GHS',
     '["collect","payout_wallet","payout_bank","refund","webhook"]'::jsonb,
     '{"fee_bps":210}'::jsonb, '{}'::jsonb, 30000, false, ''),
    ('hubtel', 'hubtel', 'Hubtel',
     'https://api.hubtel.com', 'gateway.hubtel', 'GHS',
     '["collect","payout_wallet","webhook"]'::jsonb,
     '{"fee_bps":170}'::jsonb, '{}'::jsonb, 30000, false, ''),
    ('mock', 'mock', 'Mock gateway (tests/sandbox)',
     '', 'gateway.mock', 'GHS',
     '["collect","payout_wallet","payout_bank","refund","webhook"]'::jsonb,
     '{"fee_bps":100}'::jsonb, '{}'::jsonb, 30000, false, '')
ON CONFLICT (id) DO NOTHING;

COMMIT;
