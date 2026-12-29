// Shared BFF helper for the Phase 1 auth API proxy. The Drogon API origin is
// the server-only runtimeConfig.authApiBaseUrl — never exposed to the browser.
// The browser talks only to same-origin /api/auth/*; the JWT is held in an
// HttpOnly mp_session cookie (set here, read by AuthFilter), never in JS.
import type { H3Event } from 'h3'

export const SESSION_COOKIE = 'mp_session'

export interface UpstreamResult {
  status: number
  json: Record<string, unknown> | null
}

export async function upstream(
  event: H3Event,
  path: string,
  init: { method: string; body?: unknown; token?: string },
): Promise<UpstreamResult> {
  const { authApiBaseUrl } = useRuntimeConfig(event) as {
    authApiBaseUrl?: string
  }
  const base = (authApiBaseUrl || 'http://127.0.0.1:5555').replace(/\/$/, '')
  const headers: Record<string, string> = { accept: 'application/json' }
  if (init.body !== undefined) headers['content-type'] = 'application/json'
  if (init.token) headers.authorization = `Bearer ${init.token}`

  const controller = new AbortController()
  const timer = setTimeout(() => controller.abort(), 10_000)
  try {
    const resp = await fetch(`${base}${path}`, {
      method: init.method,
      headers,
      body: init.body !== undefined ? JSON.stringify(init.body) : undefined,
      signal: controller.signal,
    })
    const json = (await resp.json().catch(() => null)) as Record<string, unknown> | null
    return { status: resp.status, json }
  } finally {
    clearTimeout(timer)
  }
}

// Sends an upstream {data|error} envelope through with the same status code.
// When the token response succeeds, the JWT is stored in the session cookie.
export function passThrough(
  event: H3Event,
  result: UpstreamResult,
): Record<string, unknown> {
  setResponseStatus(event, result.status)
  const { token } = ((result.json?.data as Record<string, unknown>) ?? {}) || {}
  if (result.status >= 200 && result.status < 300 && typeof token === 'string' && token) {
    setCookie(event, SESSION_COOKIE, token, {
      httpOnly: true,
      sameSite: 'strict',
      path: '/',
      secure: process.env.NODE_ENV === 'production',
      maxAge: 60 * 60,  // matches backend JwtExpirationTime (3600s) dev default
    })
  }
  return result.json ?? { error: { code: 'auth_unavailable', message: 'Authentication service unavailable' } }
}

export function unavailable(event: H3Event) {
  setResponseStatus(event, 503)
  return {
    error: { code: 'auth_unavailable', message: 'Authentication service unavailable' },
  }
}
