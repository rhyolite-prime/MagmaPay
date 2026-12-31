<script setup lang="ts">
import { ArrowRight, RefreshCw } from '@lucide/vue'
import type { DashboardSummary, Rail, WalletBalance } from '~/types/api'
import { formatDateTime, formatMoney } from '~/utils/format'
import { signedPrefix, typeLabel } from '~/utils/transactions'

useHead({ title: 'Dashboard' })

const summary = ref<DashboardSummary | null>(null)
const rails = ref<Rail[]>([])
const loading = ref(true)
const error = ref('')

const primaryWallet = computed<WalletBalance | undefined>(() => {
  const wallets = summary.value?.wallets ?? []
  return wallets.find((w) => w.currency === 'GHS') ?? wallets[0]
})
const currency = computed(() => primaryWallet.value?.currency ?? 'GHS')
const otherWallets = computed(() =>
  (summary.value?.wallets ?? []).filter((w) => w.walletId !== primaryWallet.value?.walletId),
)

async function load() {
  loading.value = true
  error.value = ''
  try {
    summary.value = await apiGet<DashboardSummary>('/dashboard/summary')
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
  }
}

async function loadRails() {
  try {
    rails.value = await apiGet<Rail[]>('/gateways')
  } catch {
    rails.value = []
  }
}

onMounted(() => {
  void load()
  void loadRails()
})
</script>

<template>
  <div>
    <PageHeader
      title="Dashboard"
      description="Balances, today's flows and rail health across your payment operations."
    >
      <template #actions>
        <button type="button" class="btn-ghost" :disabled="loading" @click="load()">
          <AppIcon :icon="RefreshCw" class="h-4 w-4" :class="loading ? 'animate-spin' : ''" />
          Refresh
        </button>
      </template>
    </PageHeader>

    <AlertBanner v-if="error" variant="error" class="mb-6" :message="error" />

    <div class="grid gap-4 sm:grid-cols-2 xl:grid-cols-4">
      <StatCard
        label="Available balance"
        :value="primaryWallet ? formatMoney(primaryWallet.availableMinor, currency) : '—'"
        :hint="otherWallets.length ? `+ ${otherWallets.length} more wallet${otherWallets.length > 1 ? 's' : ''} below` : 'Ready to pay out'"
      />
      <StatCard
        label="Pending settlement"
        :value="primaryWallet ? formatMoney(primaryWallet.pendingMinor, currency) : '—'"
        hint="Collected, settling to available"
      />
      <StatCard
        label="Inflow today"
        :value="summary ? formatMoney(summary.todayInflowMinor, currency) : '—'"
        hint="Succeeded collections (principal)"
      />
      <StatCard
        label="Outflow today"
        :value="summary ? formatMoney(summary.todayOutflowMinor, currency) : '—'"
        hint="Payouts + transfers out (incl. fees)"
      />
    </div>

    <div v-if="summary && summary.pendingPayouts > 0" class="mt-4">
      <NuxtLink
        to="/payouts"
        class="flex items-center justify-between rounded-xl border border-amber-200 bg-amber-50 px-4 py-3 text-sm text-amber-800 transition hover:bg-amber-100/70"
      >
        <span>
          <strong>{{ summary.pendingPayouts }}</strong>
          payout{{ summary.pendingPayouts === 1 ? '' : 's' }} in flight — awaiting rail confirmation.
        </span>
        <AppIcon :icon="ArrowRight" class="h-4 w-4 shrink-0" />
      </NuxtLink>
    </div>

    <div class="mt-6 grid gap-6 xl:grid-cols-3">
      <BaseCard class="p-5 xl:col-span-2">
        <div class="mb-2 flex items-center justify-between">
          <h2 class="text-sm font-bold text-ink">Last 7 days</h2>
          <span class="text-xs text-ink-faint">Inflow vs outflow ({{ currency }})</span>
        </div>
        <ClientOnly>
          <DashboardChart v-if="summary" :series="summary.dailySeries" :currency="currency" />
          <div v-else class="flex h-[280px] items-center justify-center text-sm text-ink-faint">
            {{ loading ? 'Loading chart…' : 'No data yet' }}
          </div>
          <template #fallback>
            <div class="h-[280px]" />
          </template>
        </ClientOnly>
      </BaseCard>

      <BaseCard class="p-5">
        <h2 class="text-sm font-bold text-ink">Payment rails</h2>
        <p class="mt-0.5 text-xs text-ink-faint">Enabled rails visible to your workspace.</p>
        <ul class="mt-4 space-y-3">
          <li v-for="rail in rails" :key="rail.id" class="flex items-center justify-between gap-3">
            <div class="min-w-0">
              <p class="truncate text-sm font-medium text-ink">{{ rail.name }}</p>
              <p class="text-[11px] uppercase tracking-wide text-ink-faint">{{ rail.type }} · {{ rail.currency }}</p>
            </div>
            <StatusBadge :status="rail.health" />
          </li>
          <li v-if="!rails.length && !loading" class="text-sm text-ink-faint">No rails reporting.</li>
          <li v-if="loading" class="text-sm text-ink-faint">Loading rails…</li>
        </ul>
      </BaseCard>
    </div>

    <div class="mt-6 grid gap-6 xl:grid-cols-3">
      <BaseCard class="overflow-hidden xl:col-span-2">
        <div class="flex items-center justify-between px-5 pt-5">
          <h2 class="text-sm font-bold text-ink">Recent transactions</h2>
          <NuxtLink to="/transactions" class="btn-link inline-flex items-center gap-1">
            View all <AppIcon :icon="ArrowRight" class="h-3.5 w-3.5" />
          </NuxtLink>
        </div>
        <div class="mt-3 overflow-x-auto">
          <table class="data-table">
            <thead>
              <tr>
                <th>Date</th>
                <th>Type</th>
                <th>Status</th>
                <th class="text-right">Amount</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="txn in summary?.recentTransactions ?? []" :key="txn.id">
                <td class="whitespace-nowrap text-[13px] text-ink-soft">{{ formatDateTime(txn.createdAt) }}</td>
                <td>{{ typeLabel(txn.type) }}</td>
                <td><StatusBadge :status="txn.status" /></td>
                <td class="tnum whitespace-nowrap text-right font-semibold">
                  {{ signedPrefix(txn) }}{{ formatMoney(txn.amountMinor, txn.currency) }}
                </td>
              </tr>
              <tr v-if="!summary?.recentTransactions?.length">
                <td colspan="4" class="py-8 text-center text-sm text-ink-faint">
                  {{ loading ? 'Loading…' : 'No transactions yet.' }}
                </td>
              </tr>
            </tbody>
          </table>
        </div>
      </BaseCard>

      <BaseCard class="p-5">
        <h2 class="text-sm font-bold text-ink">Wallets</h2>
        <ul class="mt-4 space-y-3">
          <li
            v-for="wallet in summary?.wallets ?? []"
            :key="wallet.walletId"
            class="flex items-center justify-between rounded-lg border border-line px-3.5 py-3"
          >
            <div>
              <p class="text-sm font-semibold text-ink">{{ wallet.currency }} wallet</p>
              <p class="text-[11px] text-ink-faint">Pending {{ formatMoney(wallet.pendingMinor, wallet.currency) }}</p>
            </div>
            <p class="tnum text-sm font-bold text-ink">{{ formatMoney(wallet.availableMinor, wallet.currency) }}</p>
          </li>
          <li v-if="!summary?.wallets?.length && !loading" class="text-sm text-ink-faint">No wallets yet.</li>
        </ul>
      </BaseCard>
    </div>
  </div>
</template>
