// Generic same-origin BFF proxy for the Drogon /v1 API (Phase 5). The
// browser only ever talks to /api/*; the HttpOnly mp_session cookie is
// converted to the Authorization: Bearer header here, server-side, so the
// JWT never touches browser JS or storage. Only /v1/* upstream paths are
// forwarded; everything else 404s. Responses stream back verbatim (status,
// content-type, body) so JSON envelopes and statement CSV both work.
import type { H3Event } from 'h3'
import { SESSION_COOKIE } from './authApi'

export async function forwardToUpstream(event: H3Event) {
  const url = getRequestURL(event)
  // /api/v1/payouts?x=1 -> upstream /v1/payouts?x=1
  let upstreamPath = url.pathname.replace(/^\/api/, '')
  if (upstreamPath.length > 1 && upstreamPath.endsWith('/'))
    upstreamPath = upstreamPath.slice(0, -1)
  if (!upstreamPath.startsWith('/v1/')) {
    setResponseStatus(event, 404)
    return { error: { code: 'not_found', message: 'Not found' } }
  }

  const token = getCookie(event, SESSION_COOKIE)
  if (!token) {
    setResponseStatus(event, 401)
    return { error: { code: 'unauthorized', message: 'Authentication required' } }
  }

  const { authApiBaseUrl } = useRuntimeConfig(event) as {
    authApiBaseUrl?: string
  }
  const base = (authApiBaseUrl || 'http://127.0.0.1:5555').replace(/\/$/, '')

  const method = event.method
  const headers: Record<string, string> = { authorization: `Bearer ${token}` }
  const accept = getHeader(event, 'accept')
  if (accept) headers.accept = accept
  const idempotencyKey = getHeader(event, 'idempotency-key')
  if (idempotencyKey) headers['idempotency-key'] = idempotencyKey

  let body: string | undefined
  if (method !== 'GET' && method !== 'HEAD') {
    const raw = await readRawBody(event, 'utf8').catch(() => null)
    if (raw) {
      body = raw
      headers['content-type'] =
        getHeader(event, 'content-type') || 'application/json'
    }
  }

  const controller = new AbortController()
  const timer = setTimeout(() => controller.abort(), 20_000)
  try {
    const resp = await fetch(`${base}${upstreamPath}${url.search}`, {
      method,
      headers,
      body,
      signal: controller.signal,
    })
    const text = await resp.text()
    const respHeaders = new Headers()
    const contentType = resp.headers.get('content-type')
    if (contentType) respHeaders.set('content-type', contentType)
    return new Response(text, { status: resp.status, headers: respHeaders })
  } catch {
    setResponseStatus(event, 503)
    return {
      error: {
        code: 'upstream_unavailable',
        message: 'Payments service unavailable',
      },
    }
  } finally {
    clearTimeout(timer)
  }
}
