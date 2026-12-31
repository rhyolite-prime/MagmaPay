// https://nuxt.com/docs/api/configuration/nuxt-config
// MagmaPay merchant portal — frontend scaffolded in Phase 0 from the
// BusinessDesk design scheme (shared token stylesheet + shell + auth layout,
// see app/assets/css/main.css and app/layouts). Feature screens land in
// Phase 5; the Nuxt server becomes the same-origin BFF for /api/auth/*.
import tailwindcss from '@tailwindcss/vite'

export default defineNuxtConfig({
  compatibilityDate: '2026-09-01',
  devtools: { enabled: false },

  css: ['~/assets/css/main.css'],
  vite: {
    plugins: [tailwindcss()],
    optimizeDeps: {
      include: [
        '@lucide/vue',
        'echarts/charts',
        'echarts/components',
        'echarts/core',
        'echarts/renderers',
      ],
    },
  },

  devServer: { host: '0.0.0.0', port: 3000 },
  future: { compatibilityVersion: 4 },

  // Server-only upstream URLs. Browser requests stay same-origin under /api.
  runtimeConfig: {
    // Drogon API origin for the BFF (server-side only; never exposed to the
    // browser). Local dev default matches the C++ service on port 5555.
    authApiBaseUrl: process.env.AUTH_API_BASE_URL || 'http://127.0.0.1:5555',
    public: {
      demoMode: process.env.NUXT_PUBLIC_DEMO_MODE === 'true',
    },
  },

  app: {
    head: {
      htmlAttrs: { lang: 'en' },
      titleTemplate: '%s · MagmaPay',
      title: 'MagmaPay Merchant Portal',
      meta: [
        { name: 'description', content: 'MagmaPay merchant portal — collections, payouts, transfers, statements and reports.' },
        { name: 'theme-color', content: '#0C231C' },
      ],
    },
  },

  typescript: {
    strict: true,
    typeCheck: 'build',
  },
})
