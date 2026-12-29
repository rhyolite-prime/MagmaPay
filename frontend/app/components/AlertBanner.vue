<script setup lang="ts">
import { AlertTriangle, CheckCircle2, Info } from '@lucide/vue'

withDefaults(
  defineProps<{
    variant?: 'error' | 'success' | 'info'
    title?: string
    message: string
  }>(),
  { variant: 'error' },
)

const ICONS = { error: AlertTriangle, success: CheckCircle2, info: Info }
const STYLES = {
  error: 'border-red-200 bg-red-50 text-red-800',
  success: 'border-emerald-200 bg-emerald-50 text-emerald-800',
  info: 'border-sky-200 bg-sky-50 text-sky-800',
}
</script>

<template>
  <div class="flex items-start gap-2.5 rounded-lg border px-3.5 py-3 text-xs leading-relaxed" :class="STYLES[variant]" role="alert">
    <AppIcon :icon="ICONS[variant]" class="mt-0.5 h-4 w-4 shrink-0" />
    <div>
      <p v-if="title" class="font-semibold">{{ title }}</p>
      <p>{{ message }}</p>
      <slot />
    </div>
  </div>
</template>
