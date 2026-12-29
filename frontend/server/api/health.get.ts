// BFF smoke endpoint (Phase 0 scaffold). Real /api/auth/* proxying to the
// Drogon API arrives with the Phase 1 auth API and Phase 5 portal build:
// the upstream origin is the server-only runtimeConfig.authApiBaseUrl.
export default defineEventHandler(() => ({
  status: 'ok',
  service: 'MagmaPay portal BFF',
}))
