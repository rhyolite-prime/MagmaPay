<script setup lang="ts">
import { AlertTriangle, CheckCircle2, Info, X } from '@lucide/vue'

const { toasts, dismiss } = useToast()

const ICONS = { success: CheckCircle2, error: AlertTriangle, info: Info }
const ICON_STYLES = {
  success: 'text-emerald-600',
  error: 'text-red-600',
  info: 'text-sky-600',
}
</script>

<template>
  <div class="pointer-events-none fixed bottom-4 right-4 z-[60] flex w-[min(92vw,360px)] flex-col gap-2">
    <div
      v-for="toast in toasts"
      :key="toast.id"
      class="pointer-events-auto flex items-start gap-3 rounded-xl border border-line bg-surface px-4 py-3 shadow-lg"
      role="alert"
    >
      <AppIcon :icon="ICONS[toast.kind]" class="mt-0.5 h-5 w-5 shrink-0" :class="ICON_STYLES[toast.kind]" />
      <div class="min-w-0 flex-1">
        <p class="text-sm font-semibold text-ink">{{ toast.title }}</p>
        <p v-if="toast.message" class="mt-0.5 text-xs leading-relaxed text-ink-soft">{{ toast.message }}</p>
      </div>
      <button
        type="button"
        class="rounded p-0.5 text-ink-faint transition hover:text-ink"
        :aria-label="`Dismiss ${toast.title}`"
        @click="dismiss(toast.id)"
      >
        <X class="h-4 w-4" />
      </button>
    </div>
  </div>
</template>
