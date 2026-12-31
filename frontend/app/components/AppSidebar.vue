<script setup lang="ts">
import { LogOut, ShieldCheck } from '@lucide/vue'

const route = useRoute()
const nav = useNav()
const { identity, logout } = usePortalSession()

const isActive = (to: string) =>
  to !== '' && (to === '/' ? route.path === '/' : route.path.startsWith(to))

const roleLabel = computed(() => {
  const role = identity.value?.role ?? ''
  return role ? role.charAt(0).toUpperCase() + role.slice(1) : ''
})
</script>

<template>
  <aside
    class="fixed inset-y-0 left-0 z-30 hidden w-[264px] flex-col text-white lg:flex"
    style="background: var(--brand-sidebar)"
  >
    <div class="px-5 pb-2 pt-6">
      <BrandMark dark />
    </div>

    <nav class="mt-4 flex-1 space-y-1 overflow-y-auto px-3" aria-label="Merchant workspace">
      <p class="px-2 pb-1 text-[10px] font-semibold uppercase tracking-widest text-white/40">
        Merchant workspace
      </p>
      <template v-for="item in nav" :key="item.label">
        <NuxtLink
          v-if="item.ready"
          :to="item.to"
          class="flex items-center gap-3 rounded-lg px-3 py-2.5 text-sm font-medium text-white/75 transition hover:bg-white/5 hover:text-white"
          :class="isActive(item.to) ? 'nav-active' : ''"
        >
          <AppIcon :icon="item.icon" class="h-[18px] w-[18px] shrink-0" />
          {{ item.label }}
        </NuxtLink>
        <span
          v-else
          class="flex cursor-not-allowed items-center gap-3 rounded-lg px-3 py-2.5 text-sm font-medium text-white/35"
          :title="`${item.label} arrives in ${item.badge ?? 'a later phase'}`"
        >
          <AppIcon :icon="item.icon" class="h-[18px] w-[18px] shrink-0" />
          {{ item.label }}
          <span v-if="item.badge" class="ml-auto rounded-full bg-white/10 px-2 py-0.5 text-[10px] font-semibold">
            {{ item.badge }}
          </span>
        </span>
      </template>
    </nav>

    <div class="space-y-2 px-3 pb-5">
      <div class="rounded-xl bg-white/5 p-3 text-[12px] leading-relaxed text-white/60">
        <span class="flex items-center gap-1.5 font-semibold text-white/85">
          <ShieldCheck class="h-3.5 w-3.5" /> TOTP 2FA
        </span>
        <span v-if="identity?.totpEnrolled">
          Enabled for {{ identity.email }} ({{ roleLabel }}).
        </span>
        <span v-else>
          Mandatory for portal sign-ins (Spec §12.1.1) — no session is issued
          before authenticator verification.
        </span>
      </div>
      <button
        type="button"
        class="flex w-full items-center gap-3 rounded-lg px-3 py-2 text-left text-sm text-white/60 transition hover:bg-white/5 hover:text-white"
        @click="logout()"
      >
        <AppIcon :icon="LogOut" class="h-[18px] w-[18px] shrink-0" />
        Sign out
      </button>
    </div>
  </aside>
</template>
