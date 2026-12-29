<script setup lang="ts">
useHead({ title: 'Dashboard' })
</script>

<template>
  <div>
    <PageHeader
      title="Dashboard"
      description="Available and pending balances, today's inflow/outflow, recent transactions and rail health (FR-9.1)."
    />

    <div class="grid gap-4 sm:grid-cols-2 xl:grid-cols-4">
      <StatCard label="Available balance" value="—" hint="Phase 5 (live ledger figures)" />
      <StatCard label="Pending settlement" value="—" hint="Configurable settlement batches" />
      <StatCard label="Inflow today" value="—" hint="All rails" />
      <StatCard label="Outflow today" value="—" hint="Banks, wallets, internal" />
    </div>

    <div class="mt-6">
      <EmptyState
        title="Phase 0 scaffold"
        description="The portal shell, brand tokens and components from the BusinessDesk scheme are in place. Dashboard data arrives with the Phase 1–4 APIs and the Phase 5 screens — no placeholder figures are shown."
      >
        <span class="rounded-full bg-primary-soft px-3 py-1 text-xs font-semibold text-primary-dark">
          Design scheme: BusinessDesk shared layer
        </span>
      </EmptyState>
    </div>
  </div>
</template>
