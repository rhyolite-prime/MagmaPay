// Catch-all BFF route: /api/v1/* -> Drogon /v1/* with the session cookie
// converted to a Bearer token server-side. Specific routes (/api/auth/*,
// /api/health) take precedence in the Nitro router and are unaffected.
export default defineEventHandler(async (event) => {
  return forwardToUpstream(event)
})
