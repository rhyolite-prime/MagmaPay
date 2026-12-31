// Typed wrapper over the BFF proxy (/api/v1/*). Unwraps the backend
// {data|error} envelope, maps common error codes to merchant-readable
// messages, and bounces to /login on 401 (expired/revoked session).
export interface ApiErrorBody {
  code: string
  message: string
}

export interface ApiEnvelope<T> {
  data: T
  error: ApiErrorBody | null
  meta?: unknown
}

export class ApiCallError extends Error {
  code: string
  status: number
  constructor(code: string, message: string, status: number) {
    super(message)
    this.code = code
    this.status = status
  }
}

const FRIENDLY: Record<string, string> = {
  unauthorized: 'Your session has expired. Please sign in again.',
  forbidden: 'You do not have permission to do that.',
  invalid_request: 'Please check the form and try again.',
  invalid_amount: 'Enter an amount greater than zero.',
  insufficient_funds: 'Insufficient available balance for this payment.',
  wallet_not_found: 'Wallet not found.',
  merchant_not_found: 'Merchant not found.',
  invalid_wallet: 'The destination wallet could not be used.',
  same_wallet_transfer: 'Source and destination wallets must differ.',
  beneficiary_not_found: 'Beneficiary not found.',
  beneficiary_disabled: 'That beneficiary is disabled.',
  team_member_exists: 'A team member with this email already exists.',
  invalid_email: 'Enter a valid email address.',
  invalid_role: 'Unknown role.',
  invalid_status: 'Unknown status.',
  weak_password: 'Password must be at least 8 characters.',
  invalid_credentials: 'Current password is incorrect.',
  cannot_modify_self: 'You cannot demote or disable your own admin account.',
  last_admin: 'Cannot remove the merchant’s last active admin.',
  team_member_not_found: 'Team member not found.',
  invalid_date_range: 'Invalid date range.',
  gateway_not_found: 'Payment rail not found.',
  not_implemented: 'This feature is not available yet.',
  upstream_unavailable: 'Payments service unavailable. Please try again shortly.',
  ledger_unavailable: 'Ledger service unavailable. Please try again shortly.',
  totp_required: 'Enter your authenticator code to confirm this action.',
  invalid_totp: 'That authenticator code is incorrect or has expired.',
  invalid_scope: 'One of the selected scopes is not allowed for this key type.',
  invalid_expiry: 'Expiry must be in the future.',
  api_key_revoked: 'That API key has been revoked.',
  api_key_expired: 'That API key has expired.',
  insufficient_scope: 'This API key does not have the required scope.',
  session_revoked: 'This session was revoked (password change or security reset). Please sign in again.',
  kyc_not_approved: 'KYC is not approved for this merchant — transactions are blocked.',
  payout_screened: 'Recipient failed sanctions/PEP screening and the payout was blocked.',
  screening_blocked: 'Merchant is blocked by sanctions screening.',
  kyc_documents_missing: 'Required KYC documents are missing.',
  kyc_already_approved: 'KYC is already approved for this merchant.',
  maker_checker_same_user: 'The checker must be a different person from the preparer.',
  invalid_decision: 'Please choose a valid decision.',
  return_exists: 'A return already exists for this definition and period.',
  alert_closed: 'This alert is already closed.',
  fiu_reference_required: 'An FIU reference is required to file this report.',
  acknowledgement_ref_required: 'An acknowledgement reference is required.',
  subject_not_found: 'That user was not found.',
  narrative_required: 'A narrative is required.',
}

export function friendlyApiMessage(err: unknown): string {
  if (err instanceof ApiCallError) return FRIENDLY[err.code] || err.message
  const data = (err as { data?: { error?: ApiErrorBody } })?.data
  const code = data?.error?.code
  if (code && FRIENDLY[code]) return FRIENDLY[code]
  return data?.error?.message || 'Something went wrong. Please try again.'
}

interface ApiOptions {
  method?: 'GET' | 'POST' | 'PATCH' | 'PUT' | 'DELETE'
  body?: unknown
  query?: Record<string, string | number | undefined>
  idempotencyKey?: string
}

async function handle401(status: number) {
  if (status !== 401) return
  usePortalSession().clear()
  await navigateTo('/login')
}

export async function apiFetch<T>(path: string, opts: ApiOptions = {}): Promise<T> {
  const headers: Record<string, string> = {}
  if (opts.idempotencyKey) headers['idempotency-key'] = opts.idempotencyKey
  try {
    const envelope = await $fetch<ApiEnvelope<T>>(`/api/v1${path}`, {
      method: opts.method ?? 'GET',
      body: opts.body as Record<string, unknown> | undefined,
      query: opts.query,
      headers,
    })
    if (envelope.error) {
      throw new ApiCallError(envelope.error.code, envelope.error.message, 200)
    }
    return envelope.data
  } catch (err) {
    if (err instanceof ApiCallError) {
      await handle401(err.status)
      throw err
    }
    const status = (err as { statusCode?: number })?.statusCode ?? 0
    await handle401(status)
    const body = (err as { data?: { error?: ApiErrorBody } })?.data?.error
    throw new ApiCallError(
      body?.code ?? 'request_failed',
      body?.message ?? 'Request failed. Please try again.',
      status,
    )
  }
}

export const apiGet = <T>(path: string, query?: ApiOptions['query']) =>
  apiFetch<T>(path, { query })

export const apiPost = <T>(path: string, body?: unknown, idempotencyKey?: string) =>
  apiFetch<T>(path, { method: 'POST', body, idempotencyKey })

export const apiPatch = <T>(path: string, body?: unknown) =>
  apiFetch<T>(path, { method: 'PATCH', body })

/** Idempotency-Key for a mutating request (one per logical operation). */
export function newIdempotencyKey(): string {
  return crypto.randomUUID()
}
