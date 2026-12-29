# MagmaPay Merchant Portal (frontend)

Nuxt 4 + Vue 3 + TypeScript + Tailwind CSS v4, scaffolded in **Phase 0**
from the [BusinessDesk](https://github.com/rhyolite-prime/BusinessDesk)
frontend design scheme (shared token stylesheet, shell layouts, component
kit, auth layout pattern). Full screens land in **Phase 5** of
`../docs/IMPLEMENTATION_PLAN.md`.

## Run locally

```sh
npm install
npm run dev          # http://0.0.0.0:3000
```

The Nuxt server is the BFF: browser traffic will stay same-origin under
`/api/*` and proxy to the Drogon API using the server-only
`AUTH_API_BASE_URL` origin (default `http://127.0.0.1:5555`). JWT/TOTP
cookies are HttpOnly — never in browser storage (Spec §12.1.1).

## Brand tokens

MagmaPay's palette lives in `app.config.ts` (BusinessDesk "Forest" tokens:
deep-green primary/sidebar `#1B4B42`/`#0C231C`, amber accent `#E8A33D`,
GHS/`en-GH`) and is injected as `--brand-*` variables by
`app/composables/useBrand.ts`. The stylesheet `app/assets/css/main.css`
is adapted from BusinessDesk's shared design-system CSS (Sora self-hosted).

## Phase 0 contents

- `app/layouts/default.vue` — 264px sidebar + topbar shell
- `app/layouts/auth.vue` — split brand-panel auth layout
- `app/components/` — BrandMark, AppSidebar/AppTopbar, PageHeader, StatCard,
  BaseCard, EmptyState (full kit in Phase 5)
- `app/pages/` — dashboard + transactions placeholders, login scaffold
  (no auth performed yet; Phase 1 API + Phase 5 screens)
- `server/api/health.get.ts` — BFF smoke endpoint
