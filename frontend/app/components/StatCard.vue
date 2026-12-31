<script setup lang="ts">
defineProps<{
  label: string
  value: string
  hint?: string
}>()
</script>

<template>
  <BaseCard class="p-5">
    <p class="text-[11px] font-semibold uppercase tracking-widest text-ink-faint">{{ label }}</p>
    <p class="tnum mt-2 text-2xl font-bold tracking-tight text-ink">{{ value }}</p>
    <p v-if="hint" class="mt-1 text-xs text-ink-soft">{{ hint }}</p>
  </BaseCard>
</template>
