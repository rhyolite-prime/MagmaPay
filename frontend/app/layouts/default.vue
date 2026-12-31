<script setup lang="ts">
const { brand, init } = useBrand()
init()

// Route guard: protected pages require a verified session. The backend only
// issues the session cookie after password + TOTP verification (Spec
// §12.1.1), so no identity here means redirect to sign-in — the shell (and
// any protected page content) never renders without it.
const { identity, ensure } = usePortalSession()
await ensure()
if (!identity.value) {
  await navigateTo('/login')
}
</script>

<template>
  <div class="min-h-full">
    <template v-if="identity">
      <AppSidebar />
      <div class="flex min-h-screen flex-col lg:pl-[264px]">
        <AppTopbar />
        <main class="mx-auto w-full max-w-[1400px] flex-1 px-4 py-6 sm:px-6">
          <slot />
        </main>
        <footer class="border-t border-line px-6 py-4 text-center text-[11px] text-ink-faint">
          <p>{{ brand.institutionName }} — {{ brand.tagline }}.</p>
          <p v-if="brand.footerNote" class="mt-0.5">{{ brand.footerNote }}</p>
        </footer>
      </div>
      <ToastViewport />
    </template>
    <div v-else class="flex min-h-screen items-center justify-center">
      <p class="text-sm text-ink-soft">Redirecting to sign in…</p>
    </div>
  </div>
</template>
