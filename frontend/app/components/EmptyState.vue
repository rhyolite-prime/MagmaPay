<script setup lang="ts">
defineProps<{
  title: string
  description: string
}>()
</script>

<template>
  <BaseCard class="px-6 py-14 text-center">
    <p class="text-base font-semibold text-ink">{{ title }}</p>
    <p class="mx-auto mt-2 max-w-md text-sm leading-relaxed text-ink-soft">{{ description }}</p>
    <div class="mt-5 flex justify-center gap-2">
      <slot />
    </div>
  </BaseCard>
</template>
