// GET /api/auth/me — resolves the current session server-side (JWT read from
// the HttpOnly cookie, never from browser JS) via the backend /v1/auth/me.
export default defineEventHandler(async (event) => {
  const token = getCookie(event, SESSION_COOKIE)
  if (!token) {
    setResponseStatus(event, 401)
    return { error: { code: 'unauthorized', message: 'Authentication required' } }
  }
  try {
    const result = await upstream(event, '/v1/auth/me', { method: 'GET', token })
    return passThrough(event, result)
  } catch {
    return unavailable(event)
  }
})
