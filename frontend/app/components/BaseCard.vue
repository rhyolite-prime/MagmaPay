<script setup lang="ts">
defineProps<{ class?: string }>()
</script>

<template>
  <section class="rounded-2xl border border-line bg-surface shadow-[0_1px_2px_rgba(15,23,42,0.04)]" :class="$props.class">
    <slot />
  </section>
</template>
