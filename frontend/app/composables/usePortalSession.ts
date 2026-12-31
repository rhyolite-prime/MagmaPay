// Signed-in merchant identity, resolved once per app load via the BFF
// /api/auth/me (HttpOnly cookie). The JWT itself is never visible to JS:
// presence of a session here means the backend verified password + TOTP
// (mfa enforced server-side) before issuing it.
export interface SessionIdentity {
  realm: string
  subjectType: string
  subjectId: string
  merchantId: string | null
  merchantCode: string | null
  email: string
  role: string
  totpEnrolled: boolean
  merchant?: {
    tier: string | null
    kycStatus: string
    riskLevel: string
    requireTotp: boolean
  } | null
}

interface MeEnvelope {
  data?: SessionIdentity
  error?: { code?: string; message?: string }
}

export function usePortalSession() {
  const identity = useState<SessionIdentity | null>('session-identity', () => null)
  const loaded = useState<boolean>('session-loaded', () => false)

  async function ensure(force = false): Promise<SessionIdentity | null> {
    if (identity.value && !force) return identity.value
    if (import.meta.server) {
      // SSR: forward the request cookie to the BFF; result hydrates via payload.
      const headers = useRequestHeaders(['cookie'])
      const { data, error } = await useFetch<MeEnvelope>('/api/auth/me', {
        headers,
        key: 'session-me',
      })
      loaded.value = true
      identity.value = error.value ? null : (data.value?.data ?? null)
      return identity.value
    }
    try {
      const res = await $fetch<MeEnvelope>('/api/auth/me')
      identity.value = res.data ?? null
    } catch {
      identity.value = null
    }
    loaded.value = true
    return identity.value
  }

  function clear() {
    identity.value = null
    loaded.value = false
    clearNuxtData('session-me')
  }

  async function logout() {
    clear()
    try {
      await $fetch('/api/auth/logout', { method: 'POST' })
    } catch {
      // Stateless JWT: dropping the local session is enough; the cookie is
      // cleared by the BFF when reachable.
    }
    await navigateTo('/login')
  }

  return { identity, loaded, ensure, clear, logout }
}
