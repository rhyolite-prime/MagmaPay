<script setup lang="ts">
import { Bell, Search } from '@lucide/vue'
</script>

<template>
  <header class="sticky top-0 z-20 border-b border-line bg-surface/90 backdrop-blur">
    <div class="mx-auto flex h-16 w-full max-w-[1400px] items-center gap-3 px-4 sm:px-6">
      <div class="lg:hidden">
        <BrandMark />
      </div>
      <label class="relative ml-auto hidden max-w-sm flex-1 md:block">
        <Search class="pointer-events-none absolute left-3 top-1/2 h-4 w-4 -translate-y-1/2 text-ink-faint" />
        <input
          type="search"
          disabled
          placeholder="Search transactions… (Phase 5)"
          class="w-full rounded-lg border border-line bg-canvas py-2 pl-9 pr-3 text-sm text-ink-soft placeholder:text-ink-faint focus:outline-none disabled:opacity-60"
        />
      </label>
      <button
        type="button"
        class="relative rounded-lg p-2 text-ink-soft transition hover:bg-canvas"
        aria-label="Notifications (Phase 5)"
      >
        <Bell class="h-5 w-5" />
      </button>
      <span
        class="flex h-9 w-9 items-center justify-center rounded-full text-xs font-bold text-white"
        style="background: var(--brand-primary)"
        title="Signed-in user (Phase 1/5)"
      >
        MP
      </span>
    </div>
  </header>
</template>
