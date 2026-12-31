<script setup lang="ts">
const { brand, init } = useBrand()
init()
</script>

<template>
  <div class="flex min-h-screen" style="background: var(--color-canvas)">
    <div
      class="relative hidden w-[42%] flex-col justify-between overflow-hidden p-10 text-white lg:flex"
      style="background: linear-gradient(150deg, var(--brand-primary-dark), var(--brand-sidebar))"
    >
      <div class="absolute -right-16 -top-24 h-80 w-80 rounded-full bg-white/5" />
      <div class="absolute -left-20 bottom-10 h-72 w-72 rounded-full bg-white/5" />
      <NuxtLink to="/" class="relative flex items-center gap-3">
        <BrandMark dark />
      </NuxtLink>
      <div class="relative">
        <h2 class="text-2xl font-bold leading-snug">
          Collect, pay out and reconcile<br />— in one workspace.
        </h2>
        <p class="mt-3 max-w-sm text-sm leading-relaxed text-white/70">
          Every mobile-money, bank and on-platform transfer in a single ledger,
          with statements your ERP can read.
        </p>
      </div>
      <p class="relative text-[11px] text-white/40">{{ brand.institutionName }} · {{ brand.tagline }}</p>
    </div>

    <div class="flex flex-1 items-center justify-center p-6">
      <div class="w-full max-w-md">
        <div class="mb-8 flex justify-center lg:hidden">
          <BrandMark />
        </div>
        <slot />
      </div>
    </div>
  </div>
</template>
