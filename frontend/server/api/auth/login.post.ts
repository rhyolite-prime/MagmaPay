// POST /api/auth/login — proxies merchant-realm password login to the Drogon
// API. Returns either a TOTP challenge (enrollment secret shown once when
// enrolling) or, when 2FA is not required, sets the mp_session cookie.
export default defineEventHandler(async (event) => {
  const body = await readBody<{ merchantCode?: string; email?: string; password?: string }>(event).catch(() => null)
  if (!body?.email || !body?.password) {
    setResponseStatus(event, 400)
    return { error: { code: 'invalid_request', message: 'email and password are required' } }
  }
  try {
    const result = await upstream(event, '/v1/auth/login', {
      method: 'POST',
      body: {
        realm: 'merchant',
        merchantCode: body.merchantCode ?? '',
        email: body.email,
        password: body.password,
      },
    })
    return passThrough(event, result)
  } catch {
    return unavailable(event)
  }
})
