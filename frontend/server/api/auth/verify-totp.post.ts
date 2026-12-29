// POST /api/auth/verify-totp — proxies the second factor step. On success
// the backend issues an mfa:true JWT, which passThrough stores as the
// HttpOnly mp_session cookie.
export default defineEventHandler(async (event) => {
  const body = await readBody<{ challengeId?: string; code?: string }>(event).catch(() => null)
  if (!body?.challengeId || !body?.code) {
    setResponseStatus(event, 400)
    return { error: { code: 'invalid_request', message: 'challengeId and code are required' } }
  }
  try {
    const result = await upstream(event, '/v1/auth/verify-totp', {
      method: 'POST',
      body: { challengeId: body.challengeId, code: body.code },
    })
    return passThrough(event, result)
  } catch {
    return unavailable(event)
  }
})
