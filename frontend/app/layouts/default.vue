<script setup lang="ts">
const { brand, init } = useBrand()
init()
</script>

<template>
  <div class="min-h-full">
    <AppSidebar />
    <div class="flex min-h-screen flex-col lg:pl-[264px]">
      <AppTopbar />
      <main class="mx-auto w-full max-w-[1400px] flex-1 px-4 py-6 sm:px-6">
        <slot />
      </main>
      <footer class="border-t border-line px-6 py-4 text-center text-[11px] text-ink-faint">
        <p>{{ brand.institutionName }} — {{ brand.tagline }}.</p>
        <p v-if="brand.footerNote" class="mt-0.5">{{ brand.footerNote }}</p>
      </footer>
    </div>
  </div>
</template>
