// POST /api/auth/logout — stateless JWT: clearing the BFF cookie is the
// logout. (Server-side token denylist is Phase 8 hardening.)
export default defineEventHandler(async (event) => {
  deleteCookie(event, SESSION_COOKIE, { path: '/' })
  return { data: { loggedOut: true } }
})
