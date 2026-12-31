<script setup lang="ts">
import { ChevronDown, PiggyBank, Play, RefreshCw } from '@lucide/vue'
import type { Paginated, SettlementBatch, SettlementPolicy } from '~/types/api'
import { formatDateTime, formatMoney, shortId } from '~/utils/format'

useHead({ title: 'Settlements' })

const toast = useToast()
const { identity } = usePortalSession()
const isPlatform = computed(() => identity.value?.realm === 'platform')

// ---- batches --------------------------------------------------------------
const batches = ref<SettlementBatch[]>([])
const nextCursor = ref<{ createdAt: string; id: string } | null>(null)
const loading = ref(true)
const loadingMore = ref(false)
const evaluating = ref(false)
const error = ref('')

const releasedCount = computed(() => batches.value.filter((b) => b.status === 'released').length)
const heldCount = computed(() => batches.value.filter((b) => b.status === 'held').length)
const releasedNet = computed(() =>
  batches.value.filter((b) => b.status === 'released').reduce((s, b) => s + b.netMinor, 0))

async function loadBatches(reset: boolean) {
  if (reset) {
    loading.value = true
    batches.value = []
    nextCursor.value = null
  } else {
    loadingMore.value = true
  }
  error.value = ''
  try {
    const query: Record<string, string | number | undefined> = { limit: 25 }
    if (!reset && nextCursor.value) {
      query.cursor_ts = nextCursor.value.createdAt
      query.cursor_id = nextCursor.value.id
    }
    const page = await apiGet<Paginated<SettlementBatch>>('/settlements', query)
    batches.value = reset ? page.items : [...batches.value, ...page.items]
    nextCursor.value = page.nextCursor
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
    loadingMore.value = false
  }
}

// ---- batch detail ---------------------------------------------------------
const expandedId = ref('')
const detail = ref<SettlementBatch | null>(null)
const detailLoading = ref(false)

async function toggleBatch(b: SettlementBatch) {
  if (expandedId.value === b.id) {
    expandedId.value = ''
    detail.value = null
    return
  }
  expandedId.value = b.id
  detailLoading.value = true
  try {
    detail.value = await apiGet<SettlementBatch>(`/settlements/${b.id}`)
  } catch (err) {
    toast.error('Could not load batch', friendlyApiMessage(err))
    detail.value = null
  } finally {
    detailLoading.value = false
  }
}

// ---- evaluate (platform operators) ----------------------------------------
async function evaluateNow() {
  evaluating.value = true
  try {
    const r = await apiPost<{
      batchesReleased: number
      batchesHeld: number
      itemsReleased: number
      itemsHeld: number
    }>('/settlements/evaluate', {})
    toast.success(
      'Settlement evaluation complete',
      `${r.batchesReleased} batch(es) released, ${r.batchesHeld} held · ${r.itemsReleased} item(s) settled`,
    )
    await loadBatches(true)
  } catch (err) {
    toast.error('Evaluation failed', friendlyApiMessage(err))
  } finally {
    evaluating.value = false
  }
}

// ---- policies -------------------------------------------------------------
const policies = ref<SettlementPolicy[]>([])
const policiesError = ref('')

function policySummary(p: SettlementPolicy): string {
  if (p.scheduleType === 'interval') return `Every ${p.intervalMinutes} min`
  if (p.scheduleType === 'daily_cutoff') return `Daily at ${p.cutoffTime ?? '16:00'}`
  if (p.scheduleType === 'cron') return `Cron · ${p.cronExpr ?? '—'}`
  return 'Immediate (T+0)'
}

async function loadPolicies() {
  try {
    const page = await apiGet<SettlementPolicy[]>('/settlement-policies')
    policies.value = Array.isArray(page) ? page : []
  } catch (err) {
    policiesError.value = friendlyApiMessage(err)
  }
}

onMounted(async () => {
  await Promise.all([loadBatches(true), loadPolicies()])
})
</script>

<template>
  <div>
    <PageHeader
      title="Settlements"
      description="Collected funds move from pending to available in batches, on your settlement schedule. Held batches show the reason (for example a safeguarding break)."
    >
      <template #actions>
        <button type="button" class="btn-ghost" :disabled="loading" @click="loadBatches(true)">
          <AppIcon :icon="RefreshCw" class="h-4 w-4" /> Refresh
        </button>
        <button
          v-if="isPlatform"
          type="button"
          class="btn-primary"
          :disabled="evaluating"
          @click="evaluateNow"
        >
          <AppIcon :icon="Play" class="h-4 w-4" />
          {{ evaluating ? 'Evaluating…' : 'Evaluate now' }}
        </button>
      </template>
    </PageHeader>

    <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />

    <div class="mb-6 grid gap-4 sm:grid-cols-3">
      <StatCard label="Batches loaded" :value="String(batches.length)" />
      <StatCard label="Released (net, loaded)" :value="formatMoney(releasedNet, 'GHS')" />
      <StatCard label="Held batches" :value="String(heldCount)" />
    </div>

    <div class="grid gap-6 xl:grid-cols-5">
      <!-- Batches -->
      <BaseCard class="overflow-hidden xl:col-span-3">
        <div class="border-b border-line px-5 py-4">
          <h2 class="font-semibold">Settlement batches</h2>
          <p class="text-sm text-ink-soft">
            {{ releasedCount }} released · {{ heldCount }} held in view. Select a batch for its line items.
          </p>
        </div>
        <div class="overflow-x-auto">
          <table class="data-table min-w-[680px]">
            <thead>
              <tr>
                <th>Batch</th>
                <th>Window</th>
                <th>Status</th>
                <th class="text-right">Gross</th>
                <th class="text-right">Fees</th>
                <th class="text-right">Net</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="b in batches" :key="b.id" class="cursor-pointer" @click="toggleBatch(b)">
                <td>
                  <p class="font-medium">{{ shortId(b.id) }}</p>
                  <p class="text-xs text-ink-faint">{{ formatDateTime(b.createdAt) }}</p>
                  <p v-if="b.holdReason" class="text-xs text-amber-700">{{ b.holdReason }}</p>
                </td>
                <td class="text-[13px] text-ink-soft">
                  {{ formatDateTime(b.windowStart) }} → {{ formatDateTime(b.windowEnd) }}
                  <span class="block text-xs text-ink-faint">{{ b.txnCount }} transaction(s)</span>
                </td>
                <td><StatusBadge :status="b.status" /></td>
                <td class="tnum whitespace-nowrap text-right">{{ formatMoney(b.grossMinor, 'GHS') }}</td>
                <td class="tnum whitespace-nowrap text-right text-ink-soft">{{ formatMoney(b.feeMinor, 'GHS') }}</td>
                <td class="tnum whitespace-nowrap text-right font-semibold">{{ formatMoney(b.netMinor, 'GHS') }}</td>
              </tr>
              <tr v-if="loading">
                <td colspan="6" class="py-10 text-center text-sm text-ink-faint">Loading batches…</td>
              </tr>
              <tr v-else-if="!batches.length">
                <td colspan="6" class="py-10 text-center text-sm text-ink-faint">
                  No settlement batches yet. Collected payments appear here once their settlement window closes.
                </td>
              </tr>
            </tbody>
          </table>
        </div>

        <!-- Expanded batch detail -->
        <div v-if="expandedId" class="border-t border-line bg-slate-50/60 px-5 py-4">
          <p v-if="detailLoading" class="text-sm text-ink-faint">Loading batch items…</p>
          <template v-else-if="detail">
            <p class="mb-3 text-sm font-medium">
              Batch {{ shortId(detail.id) }} · <StatusBadge :status="detail.status" />
              <span v-if="detail.holdReason" class="ml-2 text-amber-700">{{ detail.holdReason }}</span>
            </p>
            <div class="overflow-x-auto">
              <table class="data-table min-w-[560px]">
                <thead>
                  <tr>
                    <th>Transaction</th>
                    <th>Status</th>
                    <th class="text-right">Gross</th>
                    <th class="text-right">Fee</th>
                    <th class="text-right">Net</th>
                  </tr>
                </thead>
                <tbody>
                  <tr v-for="it in detail.items ?? []" :key="it.transactionId">
                    <td class="text-[13px]">{{ shortId(it.transactionId) }}</td>
                    <td>
                      <StatusBadge :status="it.status" />
                      <span v-if="it.reason" class="ml-2 text-xs text-ink-faint">{{ it.reason }}</span>
                    </td>
                    <td class="tnum text-right">{{ formatMoney(it.grossMinor, 'GHS') }}</td>
                    <td class="tnum text-right text-ink-soft">{{ formatMoney(it.feeMinor, 'GHS') }}</td>
                    <td class="tnum text-right font-semibold">{{ formatMoney(it.netMinor, 'GHS') }}</td>
                  </tr>
                  <tr v-if="!(detail.items ?? []).length">
                    <td colspan="5" class="py-6 text-center text-sm text-ink-faint">No line items in this batch.</td>
                  </tr>
                </tbody>
              </table>
            </div>
          </template>
        </div>

        <div v-if="nextCursor" class="border-t border-line px-5 py-4 text-center">
          <button type="button" class="btn-ghost" :disabled="loadingMore" @click="loadBatches(false)">
            <AppIcon :icon="ChevronDown" class="h-4 w-4" />
            {{ loadingMore ? 'Loading…' : 'Load more' }}
          </button>
        </div>
      </BaseCard>

      <!-- Policies -->
      <BaseCard class="xl:col-span-2">
        <div class="border-b border-line px-5 py-4">
          <h2 class="flex items-center gap-2 font-semibold">
            <AppIcon :icon="PiggyBank" class="h-4 w-4 text-brand-700" /> Settlement policies
          </h2>
          <p class="text-sm text-ink-soft">Effective-dated versions — changes apply from their effective date and never rewrite history.</p>
        </div>
        <AlertBanner v-if="policiesError" variant="error" class="m-5 mb-0" :message="policiesError" />
        <ul class="divide-y divide-line">
          <li v-for="p in policies" :key="p.id" class="px-5 py-4">
            <div class="flex items-center justify-between gap-3">
              <p class="font-medium">{{ policySummary(p) }}</p>
              <StatusBadge :status="p.enabled ? 'active' : 'disabled'" />
            </div>
            <p class="mt-1 text-[13px] text-ink-soft">
              {{ p.gatewayId ? `Rail · ${p.gatewayId}` : 'All rails' }}
              · hold {{ p.holdMinutes }} min · {{ p.timezone }}
              <span v-if="p.businessDayCalendar">· {{ p.businessDayCalendar }} business calendar</span>
            </p>
            <p class="text-xs text-ink-faint">
              Effective {{ formatDateTime(p.effectiveFrom) }}
              <span v-if="p.effectiveTo">→ {{ formatDateTime(p.effectiveTo) }}</span>
              <span v-else>→ current</span>
            </p>
          </li>
          <li v-if="!policies.length && !policiesError" class="px-5 py-8 text-center text-sm text-ink-faint">
            No policy configured yet — the platform default (2-hour interval) applies.
          </li>
        </ul>
        <p class="border-t border-line px-5 py-3 text-xs text-ink-faint">
          Policies are managed by MagmaPay operations. Contact support to change your settlement schedule.
        </p>
      </BaseCard>
    </div>
  </div>
</template>
