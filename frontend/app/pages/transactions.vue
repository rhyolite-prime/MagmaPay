<script setup lang="ts">
import { ChevronDown, X } from '@lucide/vue'
import type { Paginated, TransactionItem } from '~/types/api'
import { formatDate, formatDateTime, formatMoney, shortId } from '~/utils/format'
import { signedPrefix, typeLabel } from '~/utils/transactions'

useHead({ title: 'Transactions' })

const TYPE_FILTERS = [
  { value: '', label: 'All types' },
  { value: 'inflow', label: 'Collections' },
  { value: 'payout', label: 'Payouts' },
  { value: 'transfer', label: 'Transfers' },
  { value: 'reversal', label: 'Reversals' },
  { value: 'refund', label: 'Refunds' },
]
const STATUS_OPTIONS = ['', 'pending', 'processing', 'succeeded', 'failed', 'reversed']

const items = ref<TransactionItem[]>([])
const nextCursor = ref<{ createdAt: string; id: string } | null>(null)
const typeFilter = ref('')
const statusFilter = ref('')
const loading = ref(true)
const loadingMore = ref(false)
const error = ref('')
const selected = ref<TransactionItem | null>(null)
const detailLoading = ref(false)

async function load(reset: boolean) {
  if (reset) {
    loading.value = true
    items.value = []
    nextCursor.value = null
  } else {
    loadingMore.value = true
  }
  error.value = ''
  try {
    const query: Record<string, string | number | undefined> = {
      limit: 25,
      type: typeFilter.value || undefined,
      status: statusFilter.value || undefined,
    }
    if (!reset && nextCursor.value) {
      query.cursor_ts = nextCursor.value.createdAt
      query.cursor_id = nextCursor.value.id
    }
    const page = await apiGet<Paginated<TransactionItem>>('/transactions', query)
    items.value = reset ? page.items : [...items.value, ...page.items]
    nextCursor.value = page.nextCursor
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
    loadingMore.value = false
  }
}

async function openDetail(item: TransactionItem) {
  selected.value = item
  detailLoading.value = true
  try {
    selected.value = await apiGet<TransactionItem>(`/transactions/${item.id}`)
  } catch {
    // Keep the list-row snapshot if the detail fetch fails.
  } finally {
    detailLoading.value = false
  }
}

function detailRows(txn: TransactionItem): Array<[string, string]> {
  const rows: Array<[string, string]> = [
    ['Transaction ID', txn.id],
    ['Type', typeLabel(txn.type)],
    ['Status', txn.status],
    ['Amount', formatMoney(txn.amountMinor, txn.currency)],
    ['Fee', formatMoney(txn.feeMinor, txn.currency)],
    ['Currency', txn.currency],
    ['Created', formatDateTime(txn.createdAt)],
    ['Last updated', formatDateTime(txn.updatedAt)],
  ]
  if (txn.railId) rows.push(['Rail', txn.railId])
  if (txn.externalRef) rows.push(['Provider reference', txn.externalRef])
  if (txn.idempotencyKey) rows.push(['Idempotency key', txn.idempotencyKey])
  if (txn.counterpartyMerchantId) rows.push(['Counterparty merchant', txn.counterpartyMerchantId])
  if (txn.fromWalletId) rows.push(['From wallet', txn.fromWalletId])
  if (txn.toWalletId) rows.push(['To wallet', txn.toWalletId])
  if (txn.reversesTransactionId) rows.push(['Reverses', txn.reversesTransactionId])
  if (txn.settlementDueAt) rows.push(['Settlement due', formatDateTime(txn.settlementDueAt)])
  if (txn.availableAt) rows.push(['Available at', formatDateTime(txn.availableAt)])
  return rows
}

onMounted(() => void load(true))
</script>

<template>
  <div>
    <PageHeader
      title="Transactions"
      description="Every collection, payout, transfer and reversal on your ledger — select a row for the full record."
    />

    <div class="mb-5 flex flex-wrap items-center gap-2">
      <button
        v-for="f in TYPE_FILTERS"
        :key="f.value || 'all'"
        type="button"
        class="filter-chip"
        :class="typeFilter === f.value ? 'active' : ''"
        @click="typeFilter = f.value; void load(true)"
      >
        {{ f.label }}
      </button>
      <div class="ml-auto flex items-center gap-2">
        <label for="statusFilter" class="text-xs font-medium text-ink-soft">Status</label>
        <select id="statusFilter" v-model="statusFilter" class="field-input w-auto py-2" @change="load(true)">
          <option v-for="s in STATUS_OPTIONS" :key="s || 'all'" :value="s">
            {{ s ? s.charAt(0).toUpperCase() + s.slice(1) : 'All statuses' }}
          </option>
        </select>
      </div>
    </div>

    <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />

    <BaseCard class="overflow-hidden">
      <div class="overflow-x-auto">
        <table class="data-table min-w-[720px]">
          <thead>
            <tr>
              <th>Date</th>
              <th>Type</th>
              <th>Status</th>
              <th>Rail / reference</th>
              <th class="text-right">Amount</th>
              <th class="text-right">Fee</th>
            </tr>
          </thead>
          <tbody>
            <tr v-for="txn in items" :key="txn.id" class="clickable" @click="openDetail(txn)">
              <td class="whitespace-nowrap text-[13px] text-ink-soft">
                {{ formatDate(txn.createdAt) }}
                <span class="block text-[11px] text-ink-faint">{{ shortId(txn.id) }}</span>
              </td>
              <td class="font-medium">{{ typeLabel(txn.type) }}</td>
              <td><StatusBadge :status="txn.status" /></td>
              <td class="text-[13px] text-ink-soft">
                {{ txn.railId ?? 'Internal' }}
                <span v-if="txn.externalRef" class="block text-[11px] text-ink-faint">{{ txn.externalRef }}</span>
              </td>
              <td class="tnum whitespace-nowrap text-right font-semibold">
                {{ signedPrefix(txn) }}{{ formatMoney(txn.amountMinor, txn.currency) }}
              </td>
              <td class="tnum whitespace-nowrap text-right text-ink-soft">{{ formatMoney(txn.feeMinor, txn.currency) }}</td>
            </tr>
            <tr v-if="loading">
              <td colspan="6" class="py-10 text-center text-sm text-ink-faint">Loading transactions…</td>
            </tr>
            <tr v-else-if="!items.length">
              <td colspan="6" class="py-10 text-center text-sm text-ink-faint">
                No transactions match these filters yet.
              </td>
            </tr>
          </tbody>
        </table>
      </div>
      <div v-if="nextCursor" class="border-t border-line px-5 py-4 text-center">
        <button type="button" class="btn-ghost" :disabled="loadingMore" @click="load(false)">
          <AppIcon :icon="ChevronDown" class="h-4 w-4" />
          {{ loadingMore ? 'Loading…' : 'Load more' }}
        </button>
      </div>
    </BaseCard>

    <!-- Transaction detail drawer -->
    <Teleport to="body">
      <div v-if="selected" class="fixed inset-0 z-40">
        <button
          type="button"
          class="absolute inset-0 cursor-default bg-[#0C231C]/50 backdrop-blur-[2px]"
          aria-label="Close transaction details"
          @click="selected = null"
        />
        <aside class="absolute inset-y-0 right-0 flex w-[min(94vw,440px)] flex-col bg-surface shadow-xl" aria-label="Transaction details">
          <div class="flex items-center justify-between border-b border-line px-5 py-4">
            <div>
              <h2 class="text-base font-bold text-ink">{{ typeLabel(selected.type) }}</h2>
              <p class="text-xs text-ink-faint">{{ detailLoading ? 'Refreshing…' : shortId(selected.id) }} · {{ formatDateTime(selected.createdAt) }}</p>
            </div>
            <button type="button" class="rounded-lg p-2 text-ink-soft hover:bg-canvas" aria-label="Close" @click="selected = null">
              <AppIcon :icon="X" class="h-5 w-5" />
            </button>
          </div>
          <div class="flex-1 overflow-y-auto px-5 py-4">
            <div class="mb-4 flex items-center justify-between rounded-xl border border-line px-4 py-3">
              <span class="text-sm text-ink-soft">Amount</span>
              <span class="tnum text-lg font-bold text-ink">
                {{ signedPrefix(selected) }}{{ formatMoney(selected.amountMinor, selected.currency) }}
              </span>
            </div>
            <StatusBadge :status="selected.status" class="mb-4" />
            <dl class="space-y-2.5 text-sm">
              <div v-for="[k, v] in detailRows(selected)" :key="k" class="flex justify-between gap-4">
                <dt class="shrink-0 text-ink-faint">{{ k }}</dt>
                <dd class="break-all text-right font-medium text-ink">{{ v }}</dd>
              </div>
            </dl>
          </div>
        </aside>
      </div>
    </Teleport>
  </div>
</template>
