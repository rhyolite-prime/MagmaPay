<script setup lang="ts">
import { ChevronDown, RefreshCw, Scale } from '@lucide/vue'
import type { Paginated, Rail, ReconBreak } from '~/types/api'
import { formatDateTime, formatMoney, shortId } from '~/utils/format'

useHead({ title: 'Reconciliation' })

const toast = useToast()
const { identity } = usePortalSession()
const isPlatform = computed(() => identity.value?.realm === 'platform')

const BREAK_LABELS: Record<string, string> = {
  unmatched_rail_line: 'Rail line with no matching payment',
  amount_mismatch: 'Amount differs from our records',
  missing_in_statement: 'Payment missing from rail statement',
}

// ---- breaks ---------------------------------------------------------------
const breaks = ref<ReconBreak[]>([])
const nextCursor = ref<{ createdAt: string; id: string } | null>(null)
const loading = ref(true)
const loadingMore = ref(false)
const error = ref('')
const statusFilter = ref('open')

const openCount = computed(() => breaks.value.filter((b) => b.status === 'open').length)
const largestOpenDiff = computed(() => {
  let max = 0
  for (const b of breaks.value) {
    if (b.status !== 'open') continue
    const diff = Math.abs((b.expectedMinor ?? 0) - (b.actualMinor ?? 0))
    if (diff > max) max = diff
  }
  return max
})

async function loadBreaks(reset: boolean) {
  if (reset) {
    loading.value = true
    breaks.value = []
    nextCursor.value = null
  } else {
    loadingMore.value = true
  }
  error.value = ''
  try {
    const query: Record<string, string | number | undefined> = { limit: 25 }
    if (statusFilter.value) query.status = statusFilter.value
    if (!reset && nextCursor.value) {
      query.cursor_ts = nextCursor.value.createdAt
      query.cursor_id = nextCursor.value.id
    }
    const page = await apiGet<Paginated<ReconBreak>>('/reconciliation/breaks', query)
    breaks.value = reset ? page.items : [...breaks.value, ...page.items]
    nextCursor.value = page.nextCursor
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
    loadingMore.value = false
  }
}

// ---- resolve (platform operators) -----------------------------------------
const resolvingId = ref('')
const resolveStatus = ref('resolved')
const resolveNote = ref('')
const savingResolve = ref(false)

function startResolve(b: ReconBreak) {
  resolvingId.value = b.id
  resolveStatus.value = 'resolved'
  resolveNote.value = b.resolutionNote || ''
}

async function saveResolve() {
  savingResolve.value = true
  try {
    const updated = await apiPatch<ReconBreak>(
      `/reconciliation/breaks/${resolvingId.value}`,
      { status: resolveStatus.value, resolutionNote: resolveNote.value },
    )
    const i = breaks.value.findIndex((b) => b.id === updated.id)
    if (i >= 0) breaks.value[i] = updated
    toast.success('Break updated', `Status: ${updated.status}`)
    resolvingId.value = ''
  } catch (err) {
    toast.error('Could not update break', friendlyApiMessage(err))
  } finally {
    savingResolve.value = false
  }
}

// ---- statement ingestion (platform operators) ------------------------------
const rails = ref<Rail[]>([])
const ingestForm = reactive({
  gatewayId: 'mock',
  periodStart: '',
  periodEnd: '',
  source: 'api',
  linesJson: '[\n  { "externalRef": "mock:example-1", "kind": "collection", "amountMinor": 10000, "currency": "GHS" }\n]',
})
const ingesting = ref(false)
const ingestSummary = ref('')

async function ingest() {
  let lines: unknown
  try {
    lines = JSON.parse(ingestForm.linesJson)
  } catch {
    toast.error('Invalid JSON', 'The lines payload is not valid JSON.')
    return
  }
  ingesting.value = true
  ingestSummary.value = ''
  try {
    const res = await apiPost<{
      id: string
      lineCount: number
      matchSummary?: { matched?: number; mismatched?: number; unmatched?: number; missing?: number }
    }>('/reconciliation/statements', {
      gatewayId: ingestForm.gatewayId,
      periodStart: ingestForm.periodStart,
      periodEnd: ingestForm.periodEnd,
      source: ingestForm.source,
      lines,
    })
    const ms = res.matchSummary ?? {}
    ingestSummary.value =
      `Statement ingested (${res.lineCount} lines): ${ms.matched ?? 0} matched, ` +
      `${ms.mismatched ?? 0} mismatched, ${ms.unmatched ?? 0} unmatched, ${ms.missing ?? 0} missing.`
    toast.success('Statement ingested', ingestSummary.value)
    await loadBreaks(true)
  } catch (err) {
    toast.error('Ingestion failed', friendlyApiMessage(err))
  } finally {
    ingesting.value = false
  }
}

async function loadRails() {
  try {
    rails.value = await apiGet<Rail[]>('/gateways')
    if (rails.value.length && !rails.value.some((r) => r.id === ingestForm.gatewayId)) {
      ingestForm.gatewayId = rails.value[0]!.id
    }
  } catch {
    rails.value = []
  }
}

onMounted(async () => {
  const today = new Date()
  const iso = (d: Date) => d.toISOString().slice(0, 10)
  ingestForm.periodEnd = iso(today)
  ingestForm.periodStart = iso(new Date(today.getTime() - 29 * 86400000))
  await Promise.all([loadBreaks(true), loadRails()])
})
</script>

<template>
  <div>
    <PageHeader
      title="Reconciliation"
      description="Every rail statement line is matched against our ledger automatically. Breaks are the exceptions that need a human decision."
    >
      <template #actions>
        <button type="button" class="btn-ghost" :disabled="loading" @click="loadBreaks(true)">
          <AppIcon :icon="RefreshCw" class="h-4 w-4" /> Refresh
        </button>
      </template>
    </PageHeader>

    <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />

    <div class="mb-6 grid gap-4 sm:grid-cols-3">
      <StatCard label="Open breaks in view" :value="String(openCount)" />
      <StatCard label="Breaks loaded" :value="String(breaks.length)" />
      <StatCard
        label="Largest open difference"
        :value="formatMoney(largestOpenDiff, 'GHS')"
      />
    </div>

    <div class="grid gap-6 xl:grid-cols-5">
      <!-- Breaks -->
      <BaseCard class="overflow-hidden xl:col-span-3">
        <div class="flex flex-wrap items-center justify-between gap-3 border-b border-line px-5 py-4">
          <div>
            <h2 class="flex items-center gap-2 font-semibold">
              <AppIcon :icon="Scale" class="h-4 w-4 text-brand-700" /> Reconciliation breaks
            </h2>
            <p class="text-sm text-ink-soft">Expected = our ledger · Actual = rail statement.</p>
          </div>
          <select v-model="statusFilter" class="field-input w-auto py-1.5 text-[13px]" @change="loadBreaks(true)">
            <option value="open">Open only</option>
            <option value="">All statuses</option>
            <option value="resolved">Resolved</option>
            <option value="ignored">Ignored</option>
          </select>
        </div>
        <div class="overflow-x-auto">
          <table class="data-table min-w-[680px]">
            <thead>
              <tr>
                <th>Break</th>
                <th>Rail line / payment</th>
                <th>Status</th>
                <th class="text-right">Expected</th>
                <th class="text-right">Actual</th>
                <th v-if="isPlatform" class="text-right">Action</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="b in breaks" :key="b.id">
                <td>
                  <p class="font-medium">{{ BREAK_LABELS[b.breakType] ?? b.breakType }}</p>
                  <p class="text-xs text-ink-faint">{{ b.gatewayId }} · {{ formatDateTime(b.createdAt) }}</p>
                  <p v-if="b.resolutionNote" class="mt-1 text-xs text-ink-soft">“{{ b.resolutionNote }}”</p>
                </td>
                <td class="text-[13px]">
                  <span v-if="b.transactionId">Txn {{ shortId(b.transactionId) }}</span>
                  <span v-else class="text-ink-faint">—</span>
                  <span v-if="b.statementLineId" class="block text-xs text-ink-faint">Line {{ shortId(b.statementLineId) }}</span>
                </td>
                <td><StatusBadge :status="b.status" /></td>
                <td class="tnum whitespace-nowrap text-right">{{ b.expectedMinor == null ? '—' : formatMoney(b.expectedMinor, b.currency) }}</td>
                <td class="tnum whitespace-nowrap text-right">{{ b.actualMinor == null ? '—' : formatMoney(b.actualMinor, b.currency) }}</td>
                <td v-if="isPlatform" class="text-right">
                  <button
                    v-if="b.status === 'open'"
                    type="button"
                    class="btn-link text-[13px]"
                    @click="startResolve(b)"
                  >
                    Resolve…
                  </button>
                  <span v-else class="text-xs text-ink-faint">{{ b.resolvedAt ? formatDateTime(b.resolvedAt) : '' }}</span>
                </td>
              </tr>
              <tr v-if="loading">
                <td :colspan="isPlatform ? 6 : 5" class="py-10 text-center text-sm text-ink-faint">Loading breaks…</td>
              </tr>
              <tr v-else-if="!breaks.length">
                <td :colspan="isPlatform ? 6 : 5" class="py-10 text-center text-sm text-ink-faint">
                  No {{ statusFilter === 'open' ? 'open ' : '' }}breaks. Everything on the ingested statements matched.
                </td>
              </tr>
            </tbody>
          </table>
        </div>

        <!-- Resolve editor -->
        <div v-if="resolvingId" class="border-t border-line bg-slate-50/60 px-5 py-4">
          <p class="mb-3 font-medium">Resolve break {{ shortId(resolvingId) }}</p>
          <form class="grid gap-3 sm:grid-cols-[180px_1fr_auto]" @submit.prevent="saveResolve">
            <select v-model="resolveStatus" class="field-input">
              <option value="resolved">Resolved</option>
              <option value="ignored">Ignored</option>
              <option value="open">Reopen</option>
            </select>
            <input v-model="resolveNote" class="field-input" placeholder="Resolution note (kept in the audit trail)" />
            <div class="flex gap-2">
              <button type="submit" class="btn-primary" :disabled="savingResolve">
                {{ savingResolve ? 'Saving…' : 'Save' }}
              </button>
              <button type="button" class="btn-ghost" @click="resolvingId = ''">Cancel</button>
            </div>
          </form>
        </div>

        <div v-if="nextCursor" class="border-t border-line px-5 py-4 text-center">
          <button type="button" class="btn-ghost" :disabled="loadingMore" @click="loadBreaks(false)">
            <AppIcon :icon="ChevronDown" class="h-4 w-4" />
            {{ loadingMore ? 'Loading…' : 'Load more' }}
          </button>
        </div>
      </BaseCard>

      <!-- Ingestion (platform) -->
      <BaseCard v-if="isPlatform" class="xl:col-span-2">
        <div class="border-b border-line px-5 py-4">
          <h2 class="font-semibold">Ingest rail statement</h2>
          <p class="text-sm text-ink-soft">
            Lines are deduplicated by external reference and auto-matched in the same step.
          </p>
        </div>
        <form class="space-y-4 px-5 py-5" @submit.prevent="ingest">
          <div class="grid gap-4 sm:grid-cols-2">
            <div>
              <label class="field-label" for="ingGateway">Rail</label>
              <select id="ingGateway" v-model="ingestForm.gatewayId" class="field-input">
                <option v-for="r in rails" :key="r.id" :value="r.id">{{ r.id }}</option>
                <option v-if="!rails.length" value="mock">mock</option>
              </select>
            </div>
            <div>
              <label class="field-label" for="ingSource">Source</label>
              <select id="ingSource" v-model="ingestForm.source" class="field-input">
                <option value="api">API</option>
                <option value="file">File upload</option>
                <option value="manual">Manual</option>
              </select>
            </div>
            <div>
              <label class="field-label" for="ingFrom">Period start</label>
              <input id="ingFrom" v-model="ingestForm.periodStart" type="date" class="field-input" required />
            </div>
            <div>
              <label class="field-label" for="ingTo">Period end</label>
              <input id="ingTo" v-model="ingestForm.periodEnd" type="date" class="field-input" required />
            </div>
          </div>
          <div>
            <label class="field-label" for="ingLines">Statement lines (JSON array)</label>
            <textarea
              id="ingLines"
              v-model="ingestForm.linesJson"
              class="field-input font-mono text-[12px]"
              rows="7"
              spellcheck="false"
            />
            <p class="mt-1 text-xs text-ink-faint">
              Each line: <code>externalRef</code>, <code>kind</code> (collection | payout | topup),
              <code>amountMinor</code>, <code>currency</code>, optional <code>occurredAt</code>.
            </p>
          </div>
          <AlertBanner v-if="ingestSummary" variant="success" :message="ingestSummary" />
          <button type="submit" class="btn-primary w-full" :disabled="ingesting">
            {{ ingesting ? 'Ingesting…' : 'Ingest &amp; match' }}
          </button>
        </form>
      </BaseCard>

      <BaseCard v-else class="xl:col-span-2">
        <div class="px-5 py-8 text-center text-sm text-ink-faint">
          Rail statements are ingested and matched by MagmaPay operations. Breaks affecting your
          payments appear here automatically; contact support if any amount looks wrong.
        </div>
      </BaseCard>
    </div>
  </div>
</template>
