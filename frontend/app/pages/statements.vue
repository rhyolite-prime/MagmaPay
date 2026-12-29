<script setup lang="ts">
import { Download } from '@lucide/vue'
import type { Statement, WalletBalance } from '~/types/api'
import { formatDateTime, formatMoney, shortId, todayIsoDate } from '~/utils/format'

useHead({ title: 'Statements & reports' })

const toast = useToast()
const wallets = ref<WalletBalance[]>([])
const statement = ref<Statement | null>(null)
const loading = ref(false)
const downloading = ref(false)
const error = ref('')

const form = reactive({
  currency: 'GHS',
  from: todayIsoDate(-29),
  to: todayIsoDate(),
})

async function loadWallets() {
  try {
    wallets.value = await apiGet<WalletBalance[]>('/balance')
    if (wallets.value.length && !wallets.value.some((w) => w.currency === form.currency)) {
      form.currency = wallets.value[0]!.currency
    }
  } catch {
    wallets.value = []
  }
}

async function fetchStatement() {
  error.value = ''
  if (!form.from || !form.to) {
    error.value = 'Choose both a start and end date.'
    return
  }
  if (form.from > form.to) {
    error.value = 'Start date must be on or before the end date.'
    return
  }
  loading.value = true
  try {
    statement.value = await apiGet<Statement>('/statements', {
      currency: form.currency,
      from: form.from,
      to: form.to,
    })
  } catch (err) {
    statement.value = null
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
  }
}

async function downloadCsv() {
  if (!statement.value) return
  downloading.value = true
  try {
    const csv = await $fetch<string>('/api/v1/statements', {
      query: { currency: form.currency, from: form.from, to: form.to, format: 'csv' },
      responseType: 'text',
    })
    const blob = new Blob([csv], { type: 'text/csv;charset=utf-8' })
    const url = URL.createObjectURL(blob)
    const link = document.createElement('a')
    link.href = url
    link.download = `magmapay-statement-${form.currency}-${form.from}-${form.to}.csv`
    document.body.appendChild(link)
    link.click()
    link.remove()
    URL.revokeObjectURL(url)
  } catch (err) {
    toast.error('CSV download failed', friendlyApiMessage(err))
  } finally {
    downloading.value = false
  }
}

onMounted(async () => {
  await loadWallets()
  await fetchStatement()
})
</script>

<template>
  <div>
    <PageHeader
      title="Statements & reports"
      description="Customer-wallet ledger statement for any period (max 366 days) — view here or download CSV for your ERP."
    >
      <template #actions>
        <button type="button" class="btn-ghost" :disabled="!statement || downloading" @click="downloadCsv">
          <AppIcon :icon="Download" class="h-4 w-4" />
          {{ downloading ? 'Preparing…' : 'Download CSV' }}
        </button>
      </template>
    </PageHeader>

    <BaseCard class="p-5">
      <form class="grid gap-4 sm:grid-cols-2 lg:grid-cols-4" @submit.prevent="fetchStatement">
        <div>
          <label class="field-label" for="stCurrency">Wallet currency</label>
          <select id="stCurrency" v-model="form.currency" class="field-input">
            <option v-for="w in wallets" :key="w.walletId" :value="w.currency">{{ w.currency }}</option>
            <option v-if="!wallets.length" value="GHS">GHS</option>
          </select>
        </div>
        <div>
          <label class="field-label" for="stFrom">From</label>
          <input id="stFrom" v-model="form.from" type="date" class="field-input" />
        </div>
        <div>
          <label class="field-label" for="stTo">To (inclusive)</label>
          <input id="stTo" v-model="form.to" type="date" class="field-input" />
        </div>
        <div class="flex items-end">
          <button type="submit" class="btn-primary w-full" :disabled="loading">
            {{ loading ? 'Loading…' : 'Fetch statement' }}
          </button>
        </div>
      </form>
    </BaseCard>

    <AlertBanner v-if="error" variant="error" class="mt-5" :message="error" />
    <AlertBanner
      v-if="statement?.truncated"
      variant="info"
      class="mt-5"
      message="This period has more than 10,000 lines; only the first 10,000 are shown. Narrow the date range for a complete statement."
    />

    <template v-if="statement">
      <div class="mt-6 grid gap-4 sm:grid-cols-2 xl:grid-cols-4">
        <StatCard label="Opening balance" :value="formatMoney(statement.openingBalanceMinor, statement.currency)" :hint="`${statement.period.from} → ${statement.period.to}`" />
        <StatCard label="Closing balance" :value="formatMoney(statement.closingBalanceMinor, statement.currency)" :hint="`${statement.lineCount} lines`" />
        <StatCard label="Total in" :value="formatMoney(statement.totalInMinor, statement.currency)" hint="Credits in period" />
        <StatCard label="Total out" :value="formatMoney(statement.totalOutMinor, statement.currency)" hint="Debits in period" />
      </div>

      <BaseCard class="mt-6 overflow-hidden">
        <div class="overflow-x-auto">
          <table class="data-table min-w-[760px]">
            <thead>
              <tr>
                <th>Date</th>
                <th>Reference</th>
                <th>Direction</th>
                <th class="text-right">Amount</th>
                <th class="text-right">Balance after</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="line in statement.lines" :key="`${line.createdAt}-${line.idempotencyKey}`">
                <td class="whitespace-nowrap text-[13px] text-ink-soft">{{ formatDateTime(line.createdAt) }}</td>
                <td class="text-[13px] text-ink-soft">
                  {{ line.reference || line.idempotencyKey || shortId(line.transactionId) }}
                </td>
                <td>
                  <span
                    class="inline-flex rounded-full px-2 py-0.5 text-[11px] font-semibold"
                    :class="line.direction === 'credit' ? 'bg-emerald-50 text-emerald-700' : 'bg-red-50 text-red-700'"
                  >
                    {{ line.direction === 'credit' ? 'Credit' : 'Debit' }}
                  </span>
                </td>
                <td class="tnum whitespace-nowrap text-right font-semibold">
                  {{ line.direction === 'credit' ? '+' : '−' }}{{ formatMoney(line.amountMinor, statement.currency) }}
                </td>
                <td class="tnum whitespace-nowrap text-right text-ink-soft">
                  {{ line.balanceAfterMinor === null ? '—' : formatMoney(line.balanceAfterMinor, statement.currency) }}
                </td>
              </tr>
              <tr v-if="!statement.lines.length">
                <td colspan="5" class="py-10 text-center text-sm text-ink-faint">
                  No ledger lines in this period. Opening and closing balances match.
                </td>
              </tr>
            </tbody>
          </table>
        </div>
      </BaseCard>
    </template>

    <div v-else-if="loading" class="mt-6 text-sm text-ink-faint">Loading statement…</div>
  </div>
</template>
