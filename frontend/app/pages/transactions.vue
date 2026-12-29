<script setup lang="ts">
useHead({ title: 'Transactions' })
</script>

<template>
  <div>
    <PageHeader
      title="Transactions"
      description="Filterable transaction history with status timeline, rail, fees and references (FR-9.2)."
    />
    <EmptyState
      title="No transactions yet"
      description="Collections, payouts, internal transfers and refunds will appear here once the Phase 3–4 APIs are live. The table, filters and pagination components land with the Phase 5 portal build."
    />
  </div>
</template>
