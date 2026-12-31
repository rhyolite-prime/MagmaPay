<script setup lang="ts">
defineProps<{ dark?: boolean }>()
const { brand } = useBrand()
</script>

<template>
  <span class="inline-flex items-center gap-2.5">
    <span
      class="flex h-9 w-9 items-center justify-center rounded-xl text-sm font-extrabold text-white shadow-sm"
      style="background: linear-gradient(145deg, var(--brand-primary), var(--brand-primary-dark))"
    >
      M
    </span>
    <span class="leading-tight">
      <span class="block text-[15px] font-bold tracking-tight" :class="dark ? 'text-white' : 'text-ink'">
        {{ brand.productName }}
      </span>
      <span class="block text-[10px] font-medium uppercase tracking-widest" :class="dark ? 'text-white/60' : 'text-ink-faint'">
        {{ brand.currency.code }} Payments
      </span>
    </span>
  </span>
</template>
