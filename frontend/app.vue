<script setup lang="ts">
// Root component: layout + routed page (layouts/default.vue is the portal
// shell from the BusinessDesk scheme; pages opt into `auth` layout).
</script>

<template>
  <NuxtLayout>
    <NuxtPage />
  </NuxtLayout>
</template>
