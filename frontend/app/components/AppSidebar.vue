<script setup lang="ts">
import {
  ArrowLeftRight,
  FileText,
  KeyRound,
  Landmark,
  LayoutDashboard,
  ScrollText,
  Send,
  Settings,
  ShieldCheck,
} from '@lucide/vue'

const route = useRoute()
// Phase 0 scaffold: only Dashboard/Transactions pages exist; the remaining
// MagmaPay screens arrive in Phase 5 and are shown as upcoming.
const nav = [
  { label: 'Dashboard', to: '/', icon: LayoutDashboard, ready: true },
  { label: 'Transactions', to: '/transactions', icon: ArrowLeftRight, ready: true },
  { label: 'Payouts', to: '', icon: Send, ready: false },
  { label: 'Internal transfers', to: '', icon: Landmark, ready: false },
  { label: 'Statements & reports', to: '', icon: FileText, ready: false },
  { label: 'API keys', to: '', icon: KeyRound, ready: false },
  { label: 'System logs', to: '', icon: ScrollText, ready: false },
  { label: 'Settings & security', to: '', icon: Settings, ready: false },
]

const isActive = (to: string) => to !== '' && (to === '/' ? route.path === '/' : route.path.startsWith(to))
</script>

<template>
  <aside
    class="fixed inset-y-0 left-0 z-30 hidden w-[264px] flex-col text-white lg:flex"
    style="background: var(--brand-sidebar)"
  >
    <div class="px-5 pb-2 pt-6">
      <BrandMark dark />
    </div>

    <nav class="mt-4 flex-1 space-y-1 overflow-y-auto px-3">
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
          title="Arrives in Phase 5"
        >
          <AppIcon :icon="item.icon" class="h-[18px] w-[18px] shrink-0" />
          {{ item.label }}
          <span class="ml-auto rounded-full bg-white/10 px-2 py-0.5 text-[10px] font-semibold">Phase 5</span>
        </span>
      </template>
    </nav>

    <div class="space-y-2 px-3 pb-5">
      <div class="rounded-xl bg-white/5 p-3 text-[12px] leading-relaxed text-white/60">
        <span class="flex items-center gap-1.5 font-semibold text-white/85">
          <ShieldCheck class="h-3.5 w-3.5" /> TOTP 2FA
        </span>
        Mandatory for all portal sign-ins (Spec §12.1.1). Enrollment arrives with
        the Phase 1 auth API and Phase 5 screens.
      </div>
      <NuxtLink
        to="/login"
        class="flex items-center gap-3 rounded-lg px-3 py-2 text-sm text-white/60 transition hover:bg-white/5 hover:text-white"
      >
        Sign out
      </NuxtLink>
    </div>
  </aside>
</template>
