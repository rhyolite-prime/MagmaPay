<script setup lang="ts">
import { Bell, LogOut, Menu, Search, X } from '@lucide/vue'
import { initialsOf } from '~/utils/format'

const route = useRoute()
const nav = useNav()
const { identity, logout } = usePortalSession()
const drawerOpen = ref(false)

const isActive = (to: string) =>
  to !== '' && (to === '/' ? route.path === '/' : route.path.startsWith(to))

watch(() => route.path, () => {
  drawerOpen.value = false
})

const initials = computed(() => initialsOf(identity.value?.email))
</script>

<template>
  <header class="sticky top-0 z-20 border-b border-line bg-surface/90 backdrop-blur">
    <div class="mx-auto flex h-16 w-full max-w-[1400px] items-center gap-3 px-4 sm:px-6">
      <button
        type="button"
        class="rounded-lg p-2 text-ink-soft transition hover:bg-canvas lg:hidden"
        aria-label="Open navigation menu"
        @click="drawerOpen = true"
      >
        <AppIcon :icon="Menu" class="h-5 w-5" />
      </button>
      <div class="lg:hidden">
        <BrandMark />
      </div>
      <label class="relative ml-auto hidden max-w-sm flex-1 md:block">
        <Search class="pointer-events-none absolute left-3 top-1/2 h-4 w-4 -translate-y-1/2 text-ink-faint" />
        <input
          type="search"
          disabled
          title="Search is not available yet — use the filters on the Transactions page"
          placeholder="Search transactions…"
          class="w-full rounded-lg border border-line bg-canvas py-2 pl-9 pr-3 text-sm text-ink-soft placeholder:text-ink-faint focus:outline-none disabled:opacity-60"
        />
      </label>
      <button
        type="button"
        class="relative rounded-lg p-2 text-ink-soft transition hover:bg-canvas"
        aria-label="Notifications"
        title="Notifications arrive with the Phase 6 activity feed"
      >
        <Bell class="h-5 w-5" />
      </button>
      <div class="ml-auto flex items-center gap-3 md:ml-0">
        <div class="hidden text-right sm:block">
          <p class="max-w-[180px] truncate text-sm font-semibold leading-tight text-ink">
            {{ identity?.email ?? 'Signed in' }}
          </p>
          <p class="text-[11px] leading-tight text-ink-faint">
            {{ identity?.merchantCode }} · {{ identity?.role }}
          </p>
        </div>
        <span
          class="flex h-9 w-9 items-center justify-center rounded-full text-xs font-bold text-white"
          style="background: var(--brand-primary)"
          :title="identity?.email ?? 'Signed-in user'"
        >
          {{ initials }}
        </span>
      </div>
    </div>
  </header>

  <!-- Mobile navigation drawer -->
  <Teleport to="body">
    <div v-if="drawerOpen" class="fixed inset-0 z-40 lg:hidden">
      <button
        type="button"
        class="absolute inset-0 cursor-default bg-[#0C231C]/50 backdrop-blur-[2px]"
        aria-label="Close navigation menu"
        @click="drawerOpen = false"
      />
      <aside class="absolute inset-y-0 left-0 flex w-[272px] flex-col text-white shadow-xl" style="background: var(--brand-sidebar)">
        <div class="flex items-center justify-between px-5 pb-2 pt-6">
          <BrandMark dark />
          <button
            type="button"
            class="rounded-lg p-2 text-white/70 transition hover:bg-white/5 hover:text-white"
            aria-label="Close navigation menu"
            @click="drawerOpen = false"
          >
            <AppIcon :icon="X" class="h-5 w-5" />
          </button>
        </div>
        <nav class="mt-4 flex-1 space-y-1 overflow-y-auto px-3" aria-label="Merchant workspace">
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
            >
              <AppIcon :icon="item.icon" class="h-[18px] w-[18px] shrink-0" />
              {{ item.label }}
              <span v-if="item.badge" class="ml-auto rounded-full bg-white/10 px-2 py-0.5 text-[10px] font-semibold">
                {{ item.badge }}
              </span>
            </span>
          </template>
        </nav>
        <div class="px-3 pb-5">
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
    </div>
  </Teleport>
</template>
