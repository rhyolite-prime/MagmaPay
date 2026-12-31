# core/

Platform core services (no rail-specific code here), implemented in Phase 1:

- `auth/` — password hashing (PBKDF2), HS256 JWT, RFC 6238 TOTP with
  AES-256-GCM sealed secrets (Spec §12.1.1), `AuthService` login/challenge
  flow and identity resolution.
- `ledger/` — double-entry engine (FR-3): idempotent internal transfers and
  reversals, tenant-scoped balances/transactions.
- `merchants/` — merchant onboarding/lifecycle service (FR-2).
- `http/` — header-only `{data,error,meta}` envelope + `ApiError` types.
- `db/` — header-only coroutine transaction commit awaitable.
- `routing/`, `fees/`, `idempotency/`, `events/` — later phases.

CMake: subdirectory sources are collected explicitly in the root
`CMakeLists.txt` (`aux_source_directory(core/<name> ...)`) and linked with
`OpenSSL::Crypto`; add a line there when creating a new subfolder with `.cc`
files, then re-run cmake.
