<script setup lang="ts">
import {
  AlertTriangle,
  FileSearch,
  Landmark,
  Radar,
  RefreshCw,
  ShieldAlert,
  Trash2,
} from '@lucide/vue'
import { formatDateTime, formatMoney } from '~/utils/format'

useHead({ title: 'Compliance console' })

const toast = useToast()
const { identity } = usePortalSession()
const isPlatform = computed(() => identity.value?.realm === 'platform')

const state = ref<'loading' | 'ready'>('loading')
const error = ref('')
const busy = ref(false)

// ---------------------------------------------------------------- ops summary
interface OpsSummary {
  generatedAt: string
  transactions24h: { total: number; succeeded: number; failed: number; volumeMinor: number }
  queues: Record<string, number>
  merchantsByKycStatus: Record<string, number>
  safeguardingBalancesMinor: Record<string, number>
  sloBreaches: Record<string, boolean>
}
const ops = ref<OpsSummary | null>(null)

// --------------------------------------------------------------------- alerts
interface AlertItem {
  id: string
  merchantId: string | null
  ruleCode: string
  severity: string
  status: string
  subjectType: string
  subjectId: string
  summary: string
  assignedTo: string | null
  resolutionNote: string
  createdAt: string
}
const alerts = ref<AlertItem[]>([])
const alertFilter = reactive({ status: 'open', severity: '', merchant_id: '' })
const alertAction = reactive<{ alert: AlertItem | null; status: string; note: string }>({
  alert: null,
  status: 'acknowledged',
  note: '',
})

// ------------------------------------------------------------------ screening
interface ScreeningEntry {
  id: string
  source: string
  entryType: string
  name: string
  aliases: string
  country: string
  active: boolean
  createdAt: string
}
const entries = ref<ScreeningEntry[]>([])
const screenForm = reactive({ merchantId: '', kind: 'beneficiary_name', name: '', subjectId: '' })
const screenResult = ref<Record<string, unknown> | null>(null)
const entryForm = reactive({ source: '', entryType: 'individual', name: '', aliases: '', country: '' })

// ---------------------------------------------------------------- monitoring
interface MonitoringRule {
  code: string
  name: string
  description: string
  metric: string
  windowSeconds: number
  thresholdCount: number | null
  thresholdMinor: number | null
  maxSingleMinor: number | null
  severity: string
  enabled: boolean
}
const rules = ref<MonitoringRule[]>([])
const ruleEdits = reactive<Record<string, { count: string; minor: string; severity: string }>>({})

// ------------------------------------------------------------------------ SAR
interface SarCase {
  id: string
  alertId: string | null
  merchantId: string | null
  subjectName: string
  subjectRef: string
  narrative: string
  status: string
  fiuReference: string
  filedAt: string | null
  exportCount: number
  createdAt: string
}
const sarCases = ref<SarCase[]>([])
const sarFilter = reactive({ status: '' })
const sarForm = reactive({ alertId: '', merchantId: '', subjectName: '', subjectRef: '', narrative: '' })
const sarFileRef = reactive<Record<string, string>>({})

// --------------------------------------------------------------------- returns
interface ReturnDefinition {
  id: string
  code: string
  version: number
  name: string
  recipient: string
  format: string
  cadence: string
  dueRule: Record<string, unknown>
  active: boolean
}
interface RegReturn {
  id: string
  definitionId: string
  definitionCode: string
  periodStart: string
  periodEnd: string
  dueAt: string
  status: string
  checksum: string
  acknowledgementRef: string
  createdAt: string
}
const definitions = ref<ReturnDefinition[]>([])
const returns = ref<RegReturn[]>([])
const generateForm = reactive({ definitionId: '', periodStart: '', periodEnd: '' })
const ackRefs = reactive<Record<string, string>>({})

// ------------------------------------------------------------- erasure/retention
const erasureForm = reactive({ merchantId: '', email: '', reason: '', totpCode: '' })

function fail(err: unknown) {
  error.value = friendlyApiMessage(err)
}

async function loadAll() {
  state.value = 'loading'
  error.value = ''
  try {
    const [opsRes, alertsRes, entriesRes, rulesRes, sarRes, defsRes, returnsRes] =
      await Promise.allSettled([
        apiGet<OpsSummary>('/admin/ops-summary'),
        apiGet<AlertItem[]>('/compliance/alerts', {
          limit: 50,
          ...(alertFilter.status ? { status: alertFilter.status } : {}),
          ...(alertFilter.severity ? { severity: alertFilter.severity } : {}),
          ...(alertFilter.merchant_id ? { merchant_id: alertFilter.merchant_id } : {}),
        }),
        apiGet<ScreeningEntry[]>('/admin/compliance/screening-lists'),
        apiGet<MonitoringRule[]>('/admin/compliance/rules'),
        apiGet<SarCase[]>('/admin/compliance/sar', sarFilter.status ? { status: sarFilter.status } : undefined),
        apiGet<ReturnDefinition[]>('/admin/returns/definitions'),
        apiGet<RegReturn[]>('/admin/returns'),
      ])
    if (opsRes.status === 'fulfilled') ops.value = opsRes.value
    if (alertsRes.status === 'fulfilled') alerts.value = alertsRes.value
    if (entriesRes.status === 'fulfilled') entries.value = entriesRes.value
    if (rulesRes.status === 'fulfilled') {
      rules.value = rulesRes.value
      for (const r of rules.value) {
        ruleEdits[r.code] = {
          count: r.thresholdCount?.toString() ?? '',
          minor: r.thresholdMinor?.toString() ?? '',
          severity: r.severity,
        }
      }
    }
    if (sarRes.status === 'fulfilled') sarCases.value = sarRes.value
    if (defsRes.status === 'fulfilled') {
      definitions.value = defsRes.value
      if (!generateForm.definitionId && definitions.value.length) {
        generateForm.definitionId = definitions.value[0]!.id
      }
    }
    if (returnsRes.status === 'fulfilled') returns.value = returnsRes.value
    const rejected = [opsRes, alertsRes, entriesRes, rulesRes, sarRes, defsRes, returnsRes].find(
      (r) => r.status === 'rejected',
    )
    if (rejected && rejected.status === 'rejected') fail(rejected.reason)
    state.value = 'ready'
  } catch (err) {
    state.value = 'ready'
    fail(err)
  }
}

// ------------------------------------------------------------------- actions
async function updateAlert() {
  if (!alertAction.alert) return
  busy.value = true
  error.value = ''
  try {
    await apiPatch(`/compliance/alerts/${alertAction.alert.id}`, {
      status: alertAction.status,
      resolutionNote: alertAction.note.trim() || undefined,
    })
    toast.success('Alert updated')
    alertAction.alert = null
    alertAction.note = ''
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function runScreening() {
  busy.value = true
  error.value = ''
  screenResult.value = null
  try {
    screenResult.value = await apiPost<Record<string, unknown>>('/admin/compliance/screen', {
      merchantId: screenForm.merchantId.trim() || undefined,
      kind: screenForm.kind,
      name: screenForm.name.trim(),
      subjectId: screenForm.subjectId.trim() || undefined,
    })
    toast.success('Screening complete', `Decision: ${String(screenResult.value.decision)}`)
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function addEntry() {
  busy.value = true
  error.value = ''
  try {
    await apiPost('/admin/compliance/screening-lists', {
      source: entryForm.source.trim(),
      entryType: entryForm.entryType,
      name: entryForm.name.trim(),
      aliases: entryForm.aliases.trim(),
      country: entryForm.country.trim(),
    })
    toast.success('Screening entry added')
    entryForm.source = entryForm.name = entryForm.aliases = entryForm.country = ''
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function toggleEntry(entry: ScreeningEntry) {
  busy.value = true
  error.value = ''
  try {
    await apiPatch(`/admin/compliance/screening-lists/${entry.id}`, { active: !entry.active })
    toast.success(entry.active ? 'Entry deactivated' : 'Entry activated')
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function evaluateMonitoring() {
  busy.value = true
  error.value = ''
  try {
    const summary = await apiPost<{ alertsCreated: number; merchantsEvaluated: number }>(
      '/admin/compliance/evaluate',
      {},
    )
    toast.success(
      'Monitoring evaluation complete',
      `${summary.alertsCreated} new alert(s) across ${summary.merchantsEvaluated} merchant(s)`,
    )
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function saveRule(rule: MonitoringRule) {
  const edit = ruleEdits[rule.code]
  if (!edit) return
  busy.value = true
  error.value = ''
  try {
    await apiPatch(`/admin/compliance/rules/${rule.code}`, {
      thresholdCount: edit.count.trim() ? Number(edit.count) : -1,
      thresholdMinor: edit.minor.trim() ? Number(edit.minor) : -1,
      severity: edit.severity,
    })
    toast.success('Rule updated', rule.name)
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function toggleRule(rule: MonitoringRule) {
  busy.value = true
  error.value = ''
  try {
    await apiPatch(`/admin/compliance/rules/${rule.code}`, { enabled: !rule.enabled })
    toast.success(rule.enabled ? 'Rule disabled' : 'Rule enabled', rule.name)
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function createSar() {
  busy.value = true
  error.value = ''
  try {
    await apiPost('/admin/compliance/sar', {
      alertId: sarForm.alertId.trim() || undefined,
      merchantId: sarForm.merchantId.trim() || undefined,
      subjectName: sarForm.subjectName.trim(),
      subjectRef: sarForm.subjectRef.trim(),
      narrative: sarForm.narrative.trim(),
    })
    toast.success('SAR case opened')
    sarForm.alertId = sarForm.subjectName = sarForm.subjectRef = sarForm.narrative = ''
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function sarTransition(sar: SarCase, action: 'approve' | 'file') {
  busy.value = true
  error.value = ''
  try {
    const body: Record<string, unknown> = {}
    if (action === 'file') {
      const ref = sarFileRef[sar.id]?.trim()
      if (!ref) {
        error.value = 'Enter the FIU reference before filing.'
        busy.value = false
        return
      }
      body.fiuReference = ref
    }
    await apiPost(`/admin/compliance/sar/${sar.id}/${action}`, body)
    toast.success(action === 'approve' ? 'SAR approved' : 'SAR filed with FIU')
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function generateReturn() {
  busy.value = true
  error.value = ''
  try {
    await apiPost('/admin/returns/generate', {
      definitionId: generateForm.definitionId,
      periodStart: generateForm.periodStart,
      periodEnd: generateForm.periodEnd,
    })
    toast.success('Return generated', 'Snapshot sealed with checksum — awaiting checker review.')
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function returnTransition(ret: RegReturn, action: string) {
  busy.value = true
  error.value = ''
  try {
    const body: Record<string, unknown> = {}
    if (action === 'acknowledge' || action === 'reject') {
      const ref = ackRefs[ret.id]?.trim()
      if (action === 'acknowledge' && !ref) {
        error.value = 'Enter the acknowledgement reference first.'
        busy.value = false
        return
      }
      if (ref) body.reference = ref
    }
    await apiPost(`/admin/returns/${ret.id}/${action}`, body)
    toast.success(`Return ${action} complete`)
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

function download(filename: string, text: string) {
  const blob = new Blob([text], { type: 'text/plain;charset=utf-8' })
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  a.href = url
  a.download = filename
  a.click()
  URL.revokeObjectURL(url)
}

async function downloadExport(path: string, filename: string) {
  busy.value = true
  error.value = ''
  try {
    const res = await fetch(path, { credentials: 'include' })
    const text = await res.text()
    if (!res.ok) throw new Error(`Export failed (${res.status})`)
    let body = text
    try {
      const parsed = JSON.parse(text) as { data?: unknown }
      if (parsed && typeof parsed === 'object' && 'data' in parsed) {
        body = JSON.stringify(parsed.data, null, 2)
      }
    } catch {
      // Raw CSV/text body — export as-is.
    }
    download(filename, body)
    toast.success('Export downloaded')
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function runErasure() {
  busy.value = true
  error.value = ''
  try {
    const body: Record<string, unknown> = {
      merchantId: erasureForm.merchantId.trim(),
      email: erasureForm.email.trim(),
      reason: erasureForm.reason.trim(),
    }
    if (erasureForm.totpCode.trim()) body.totpCode = erasureForm.totpCode.trim()
    const out = await apiPost<{ scrubbedAuditRows?: number }>('/admin/compliance/erasure', body)
    toast.success(
      'Subject erased',
      `Account disabled; ${out.scrubbedAuditRows ?? 0} audit row(s) scrubbed.`,
    )
    erasureForm.email = erasureForm.reason = erasureForm.totpCode = ''
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

async function runRetention() {
  busy.value = true
  error.value = ''
  try {
    const out = await apiPost<{ scrubbed?: number }>('/admin/compliance/audit-retention/run', {})
    toast.success('Retention job complete', `${out.scrubbed ?? 0} audit row(s) scrubbed beyond the retention horizon.`)
    await loadAll()
  } catch (err) {
    fail(err)
  } finally {
    busy.value = false
  }
}

const QUEUE_LABELS: Record<string, string> = {
  pendingPayouts: 'Pending payouts',
  deadWebhooks: 'Dead-letter webhooks',
  openReconBreaks: 'Open recon breaks',
  openAlerts: 'Open alerts',
  criticalAlerts: 'Critical alerts',
  heldSettlementBatches: 'Held settlement batches',
  overdueReturns: 'Overdue returns',
}

onMounted(() => void loadAll())
</script>

<template>
  <div>
    <PageHeader
      title="Compliance console"
      description="Screening, monitoring, SAR cases, regulatory returns and privacy operations (FR-16). Platform compliance roles only."
    >
      <template #actions>
        <button type="button" class="btn-ghost" :disabled="busy" @click="loadAll">
          <AppIcon :icon="RefreshCw" class="h-4 w-4" /> Refresh
        </button>
      </template>
    </PageHeader>

    <div v-if="state === 'loading'" class="text-sm text-ink-faint">Loading compliance workspace…</div>

    <template v-else-if="!isPlatform">
      <EmptyState
        title="Platform access required"
        description="The compliance console is restricted to platform super-admin, operator and compliance roles. Merchant users manage verification under Verification & KYC."
      />
    </template>

    <template v-else>
      <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />

      <!-- ---------------------------------------------------------- ops summary -->
      <BaseCard v-if="ops" class="mb-6 p-5">
        <div class="flex flex-wrap items-center gap-2">
          <AppIcon :icon="Radar" class="h-4 w-4 text-emerald-600" />
          <h2 class="text-sm font-bold text-ink">Operations summary</h2>
          <span class="text-xs text-ink-faint">Generated {{ formatDateTime(ops.generatedAt) }}</span>
          <span
            v-if="Object.values(ops.sloBreaches).some(Boolean)"
            class="ml-auto inline-flex items-center gap-1 text-xs font-semibold text-red-600"
          >
            <AppIcon :icon="AlertTriangle" class="h-3.5 w-3.5" /> SLO breach active
          </span>
        </div>
        <div class="mt-4 grid grid-cols-2 gap-3 sm:grid-cols-4">
          <div class="rounded-lg bg-canvas px-3 py-2">
            <p class="text-[11px] font-semibold tracking-wide text-ink-faint uppercase">Txns (24h)</p>
            <p class="text-lg font-bold text-ink">{{ ops.transactions24h.total }}</p>
            <p class="text-[11px] text-ink-faint">
              {{ ops.transactions24h.succeeded }} succeeded · {{ ops.transactions24h.failed }} failed
            </p>
          </div>
          <div class="rounded-lg bg-canvas px-3 py-2">
            <p class="text-[11px] font-semibold tracking-wide text-ink-faint uppercase">Volume (24h)</p>
            <p class="text-lg font-bold text-ink">{{ formatMoney(ops.transactions24h.volumeMinor, 'GHS') }}</p>
          </div>
          <div v-for="(count, key) in ops.queues" :key="key" class="rounded-lg bg-canvas px-3 py-2">
            <p class="text-[11px] font-semibold tracking-wide text-ink-faint uppercase">
              {{ QUEUE_LABELS[key] ?? key }}
            </p>
            <p class="text-lg font-bold" :class="count > 0 ? 'text-red-600' : 'text-ink'">{{ count }}</p>
          </div>
        </div>
        <div class="mt-3 flex flex-wrap gap-x-6 gap-y-1 text-xs text-ink-soft">
          <span v-for="(count, status) in ops.merchantsByKycStatus" :key="status">
            KYC {{ status.replace(/_/g, ' ') }}: <strong class="text-ink">{{ count }}</strong>
          </span>
          <span v-for="(bal, acct) in ops.safeguardingBalancesMinor" :key="acct">
            Safeguarding {{ acct }}: <strong class="text-ink">{{ formatMoney(bal, 'GHS') }}</strong>
          </span>
        </div>
      </BaseCard>

      <!-- ---------------------------------------------------------------- alerts -->
      <BaseCard class="mb-6 p-5">
        <div class="flex flex-wrap items-center gap-2">
          <AppIcon :icon="ShieldAlert" class="h-4 w-4 text-red-600" />
          <h2 class="text-sm font-bold text-ink">Compliance alerts</h2>
          <form class="ml-auto flex flex-wrap items-end gap-2" @submit.prevent="loadAll">
            <div>
              <label class="field-label" for="alertStatus">Status</label>
              <select id="alertStatus" v-model="alertFilter.status" class="field-input">
                <option value="">All</option>
                <option value="open">Open</option>
                <option value="acknowledged">Acknowledged</option>
                <option value="escalated">Escalated</option>
                <option value="closed">Closed</option>
              </select>
            </div>
            <div>
              <label class="field-label" for="alertSeverity">Severity</label>
              <select id="alertSeverity" v-model="alertFilter.severity" class="field-input">
                <option value="">All</option>
                <option value="critical">Critical</option>
                <option value="high">High</option>
                <option value="medium">Medium</option>
                <option value="low">Low</option>
              </select>
            </div>
            <button type="submit" class="btn-primary" :disabled="busy">Apply</button>
          </form>
        </div>

        <div v-if="!alerts.length" class="mt-4 text-sm text-ink-soft">No alerts match these filters.</div>
        <div v-else class="mt-4 divide-y divide-line">
          <div v-for="alert in alerts" :key="alert.id" class="flex flex-wrap items-center gap-2 py-3">
            <StatusBadge :status="alert.severity === 'critical' ? 'failed' : alert.status === 'open' ? 'open' : 'acknowledged'" />
            <span class="font-mono text-[12px] font-semibold text-ink">{{ alert.ruleCode }}</span>
            <span class="min-w-0 flex-1 text-sm text-ink-soft">{{ alert.summary }}</span>
            <span class="text-xs text-ink-faint">{{ formatDateTime(alert.createdAt) }}</span>
            <button
              type="button"
              class="btn-link"
              :disabled="busy"
              @click="alertAction.alert = alert; alertAction.status = 'acknowledged'; alertAction.note = ''"
            >
              Triage
            </button>
          </div>
        </div>

        <form
          v-if="alertAction.alert"
          class="mt-4 flex flex-wrap items-end gap-3 rounded-lg border border-amber-200 bg-amber-50 p-4"
          @submit.prevent="updateAlert"
        >
          <div class="min-w-[200px] flex-1">
            <label class="field-label" for="alertActionStatus">New status</label>
            <select id="alertActionStatus" v-model="alertAction.status" class="field-input">
              <option value="acknowledged">Acknowledged</option>
              <option value="escalated">Escalated</option>
              <option value="closed">Closed</option>
              <option value="open">Reopen</option>
            </select>
          </div>
          <div class="min-w-[240px] flex-[2]">
            <label class="field-label" for="alertActionNote">Resolution note</label>
            <input id="alertActionNote" v-model="alertAction.note" class="field-input" placeholder="Triage outcome" />
          </div>
          <button type="submit" class="btn-primary" :disabled="busy">Apply</button>
          <button type="button" class="btn-link" @click="alertAction.alert = null">Cancel</button>
        </form>
      </BaseCard>

      <!-- -------------------------------------------------------------- screening -->
      <BaseCard class="mb-6 p-5">
        <h2 class="flex items-center gap-2 text-sm font-bold text-ink">
          <AppIcon :icon="FileSearch" class="h-4 w-4 text-emerald-600" /> Sanctions / PEP screening
        </h2>
        <form class="mt-4 grid gap-4 sm:grid-cols-4" @submit.prevent="runScreening">
          <div>
            <label class="field-label" for="screenKind">Subject kind</label>
            <select id="screenKind" v-model="screenForm.kind" class="field-input">
              <option value="merchant">Merchant</option>
              <option value="beneficiary_name">Beneficiary name</option>
              <option value="payout_dest">Payout destination</option>
            </select>
          </div>
          <div class="sm:col-span-2">
            <label class="field-label" for="screenName">Name to screen</label>
            <input id="screenName" v-model="screenForm.name" class="field-input" required placeholder="Full legal name" />
          </div>
          <div>
            <label class="field-label" for="screenMerchant">Merchant ID (optional)</label>
            <input id="screenMerchant" v-model="screenForm.merchantId" class="field-input font-mono text-[12px]" />
          </div>
          <div class="sm:col-span-4">
            <button type="submit" class="btn-primary" :disabled="busy || !screenForm.name.trim()">
              {{ busy ? 'Screening…' : 'Run screening' }}
            </button>
            <span v-if="screenResult" class="ml-3 text-sm text-ink-soft">
              Decision: <strong class="text-ink">{{ String(screenResult.decision) }}</strong>
              <template v-if="screenResult.matchedName">
                — matched {{ String(screenResult.source) }} entry “{{ String(screenResult.matchedName) }}”
                ({{ String(screenResult.scoreBps) }} bps)
              </template>
            </span>
          </div>
        </form>

        <div class="mt-6 border-t border-line pt-4">
          <h3 class="text-xs font-bold tracking-wide text-ink-faint uppercase">Screening lists</h3>
          <form class="mt-3 grid gap-3 sm:grid-cols-5" @submit.prevent="addEntry">
            <div>
              <label class="field-label" for="entrySource">Source</label>
              <input id="entrySource" v-model="entryForm.source" class="field-input" placeholder="e.g. OFAC" required />
            </div>
            <div>
              <label class="field-label" for="entryType">Type</label>
              <select id="entryType" v-model="entryForm.entryType" class="field-input">
                <option value="individual">Individual</option>
                <option value="entity">Entity</option>
              </select>
            </div>
            <div class="sm:col-span-2">
              <label class="field-label" for="entryName">Name</label>
              <input id="entryName" v-model="entryForm.name" class="field-input" required />
            </div>
            <div>
              <label class="field-label" for="entryCountry">Country</label>
              <input id="entryCountry" v-model="entryForm.country" class="field-input" placeholder="ISO-2" />
            </div>
            <div class="sm:col-span-4">
              <label class="field-label" for="entryAliases">Aliases (comma-separated, optional)</label>
              <input id="entryAliases" v-model="entryForm.aliases" class="field-input" />
            </div>
            <div class="self-end">
              <button type="submit" class="btn-primary" :disabled="busy">Add entry</button>
            </div>
          </form>
          <div v-if="entries.length" class="mt-4 divide-y divide-line">
            <div v-for="entry in entries" :key="entry.id" class="flex flex-wrap items-center gap-2 py-2">
              <span class="font-mono text-[12px] font-semibold text-ink">{{ entry.source }}</span>
              <span class="text-sm text-ink">{{ entry.name }}</span>
              <span v-if="entry.aliases" class="text-xs text-ink-faint">({{ entry.aliases }})</span>
              <StatusBadge :status="entry.active ? 'active' : 'disabled'" />
              <button type="button" class="btn-link ml-auto" :disabled="busy" @click="toggleEntry(entry)">
                {{ entry.active ? 'Deactivate' : 'Activate' }}
              </button>
            </div>
          </div>
        </div>
      </BaseCard>

      <!-- ------------------------------------------------------------- monitoring -->
      <BaseCard class="mb-6 p-5">
        <div class="flex flex-wrap items-center gap-2">
          <h2 class="text-sm font-bold text-ink">Transaction monitoring rules</h2>
          <button type="button" class="btn-primary ml-auto" :disabled="busy" @click="evaluateMonitoring">
            Run evaluation now
          </button>
        </div>
        <div class="mt-4 space-y-3">
          <div v-for="rule in rules" :key="rule.code" class="rounded-lg border border-line p-4">
            <div class="flex flex-wrap items-center gap-2">
              <span class="font-mono text-[12px] font-semibold text-ink">{{ rule.code }}</span>
              <span class="text-sm font-medium text-ink">{{ rule.name }}</span>
              <StatusBadge :status="rule.enabled ? 'active' : 'disabled'" />
              <button type="button" class="btn-link ml-auto" :disabled="busy" @click="toggleRule(rule)">
                {{ rule.enabled ? 'Disable' : 'Enable' }}
              </button>
            </div>
            <p class="mt-1 text-xs text-ink-soft">{{ rule.description }}</p>
            <div v-if="ruleEdits[rule.code]" class="mt-3 flex flex-wrap items-end gap-3">
              <div v-if="rule.thresholdCount !== null">
                <label class="field-label" :for="`rc-${rule.code}`">Threshold count</label>
                <input :id="`rc-${rule.code}`" v-model="ruleEdits[rule.code]!.count" type="number" min="0" class="field-input w-32" />
              </div>
              <div v-if="rule.thresholdMinor !== null">
                <label class="field-label" :for="`rm-${rule.code}`">Threshold (minor)</label>
                <input :id="`rm-${rule.code}`" v-model="ruleEdits[rule.code]!.minor" type="number" min="0" class="field-input w-40" />
              </div>
              <div>
                <label class="field-label" :for="`rs-${rule.code}`">Severity</label>
                <select :id="`rs-${rule.code}`" v-model="ruleEdits[rule.code]!.severity" class="field-input">
                  <option value="low">Low</option>
                  <option value="medium">Medium</option>
                  <option value="high">High</option>
                  <option value="critical">Critical</option>
                </select>
              </div>
              <button type="button" class="btn-ghost" :disabled="busy" @click="saveRule(rule)">Save</button>
            </div>
          </div>
          <p v-if="!rules.length" class="text-sm text-ink-soft">No monitoring rules configured.</p>
        </div>
      </BaseCard>

      <!-- ------------------------------------------------------------------- SAR -->
      <BaseCard class="mb-6 p-5">
        <h2 class="text-sm font-bold text-ink">Suspicious activity reports (SAR/STR)</h2>
        <form class="mt-4 grid gap-4 sm:grid-cols-3" @submit.prevent="createSar">
          <div>
            <label class="field-label" for="sarAlert">Source alert (optional)</label>
            <select id="sarAlert" v-model="sarForm.alertId" class="field-input">
              <option value="">— none —</option>
              <option v-for="a in alerts" :key="a.id" :value="a.id">{{ a.ruleCode }} · {{ a.id.slice(0, 8) }}</option>
            </select>
          </div>
          <div>
            <label class="field-label" for="sarMerchant">Merchant ID (optional)</label>
            <input id="sarMerchant" v-model="sarForm.merchantId" class="field-input font-mono text-[12px]" />
          </div>
          <div>
            <label class="field-label" for="sarSubjectName">Subject name</label>
            <input id="sarSubjectName" v-model="sarForm.subjectName" class="field-input" required />
          </div>
          <div>
            <label class="field-label" for="sarSubjectRef">Subject reference</label>
            <input id="sarSubjectRef" v-model="sarForm.subjectRef" class="field-input" placeholder="Account / wallet / beneficiary ref" />
          </div>
          <div class="sm:col-span-2">
            <label class="field-label" for="sarNarrative">Narrative</label>
            <input id="sarNarrative" v-model="sarForm.narrative" class="field-input" required placeholder="What looks suspicious and why" />
          </div>
          <div class="sm:col-span-3">
            <button type="submit" class="btn-primary" :disabled="busy || !sarForm.narrative.trim()">
              Open SAR case
            </button>
          </div>
        </form>

        <div class="mt-5 flex items-end gap-2">
          <div>
            <label class="field-label" for="sarStatusFilter">Status filter</label>
            <select id="sarStatusFilter" v-model="sarFilter.status" class="field-input">
              <option value="">All</option>
              <option value="draft">Draft</option>
              <option value="approved">Approved</option>
              <option value="filed">Filed</option>
              <option value="rejected">Rejected</option>
            </select>
          </div>
          <button type="button" class="btn-ghost" :disabled="busy" @click="loadAll">Apply</button>
        </div>

        <div v-if="!sarCases.length" class="mt-4 text-sm text-ink-soft">No SAR cases.</div>
        <div v-else class="mt-4 space-y-3">
          <div v-for="sar in sarCases" :key="sar.id" class="rounded-lg border border-line p-4">
            <div class="flex flex-wrap items-center gap-2">
              <span class="text-sm font-semibold text-ink">{{ sar.subjectName }}</span>
              <StatusBadge :status="sar.status" />
              <span v-if="sar.fiuReference" class="font-mono text-[12px] text-ink-faint">FIU: {{ sar.fiuReference }}</span>
              <span class="text-xs text-ink-faint">{{ formatDateTime(sar.createdAt) }}</span>
            </div>
            <p class="mt-1 text-sm text-ink-soft">{{ sar.narrative }}</p>
            <div class="mt-3 flex flex-wrap items-end gap-2">
              <button
                v-if="sar.status === 'draft'"
                type="button"
                class="btn-ghost"
                :disabled="busy"
                @click="sarTransition(sar, 'approve')"
              >
                Approve
              </button>
              <template v-if="sar.status === 'approved'">
                <div class="min-w-[200px] flex-1">
                  <label class="field-label" :for="`fiu-${sar.id}`">FIU reference</label>
                  <input :id="`fiu-${sar.id}`" v-model="sarFileRef[sar.id]" class="field-input" placeholder="e.g. FIU-2026-000123" />
                </div>
                <button type="button" class="btn-primary" :disabled="busy" @click="sarTransition(sar, 'file')">
                  File with FIU
                </button>
              </template>
              <button
                type="button"
                class="btn-link"
                :disabled="busy"
                @click="downloadExport(`/api/v1/admin/compliance/sar/${sar.id}/export`, `sar-${sar.id.slice(0, 8)}.json`)"
              >
                Export FIU payload
              </button>
            </div>
          </div>
        </div>
      </BaseCard>

      <!-- ---------------------------------------------------------------- returns -->
      <BaseCard class="mb-6 p-5">
        <h2 class="flex items-center gap-2 text-sm font-bold text-ink">
          <AppIcon :icon="Landmark" class="h-4 w-4 text-emerald-600" /> Regulatory returns (Bank of Ghana)
        </h2>
        <p class="mt-1 text-xs leading-relaxed text-ink-faint">
          Returns are generated from versioned definitions into immutable, checksummed snapshots.
          Maker-checker enforced: the preparer cannot check their own return.
        </p>
        <div v-if="definitions.length" class="mt-3 flex flex-wrap gap-2">
          <span
            v-for="def in definitions"
            :key="def.id"
            class="rounded-full bg-canvas px-3 py-1 text-[11px] font-semibold text-ink-soft"
          >
            {{ def.code }} v{{ def.version }} · {{ def.cadence }} · due
            {{ def.dueRule.day_of_month ? `day ${def.dueRule.day_of_month} of next month` : `+${def.dueRule.days_after_period_end ?? '?'}d` }}
          </span>
        </div>
        <form class="mt-4 grid gap-4 sm:grid-cols-4" @submit.prevent="generateReturn">
          <div class="sm:col-span-2">
            <label class="field-label" for="retDef">Definition</label>
            <select id="retDef" v-model="generateForm.definitionId" class="field-input" required>
              <option v-for="def in definitions" :key="def.id" :value="def.id">
                {{ def.code }} v{{ def.version }} — {{ def.name }}
              </option>
            </select>
          </div>
          <div>
            <label class="field-label" for="retStart">Period start</label>
            <input id="retStart" v-model="generateForm.periodStart" type="date" class="field-input" required />
          </div>
          <div>
            <label class="field-label" for="retEnd">Period end</label>
            <input id="retEnd" v-model="generateForm.periodEnd" type="date" class="field-input" required />
          </div>
          <div class="sm:col-span-4">
            <button type="submit" class="btn-primary" :disabled="busy || !generateForm.definitionId">
              Generate return snapshot
            </button>
          </div>
        </form>

        <div v-if="!returns.length" class="mt-5 text-sm text-ink-soft">No returns generated yet.</div>
        <div v-else class="mt-5 space-y-3">
          <div v-for="ret in returns" :key="ret.id" class="rounded-lg border border-line p-4">
            <div class="flex flex-wrap items-center gap-2">
              <span class="font-mono text-[12px] font-semibold text-ink">{{ ret.definitionCode }}</span>
              <StatusBadge :status="ret.status" />
              <span class="text-xs text-ink-faint">
                {{ ret.periodStart }} → {{ ret.periodEnd }} · due {{ formatDateTime(ret.dueAt) }}
              </span>
              <code class="ml-auto font-mono text-[11px] text-ink-faint">sha256:{{ ret.checksum.slice(0, 12) }}…</code>
            </div>
            <div class="mt-3 flex flex-wrap items-end gap-2">
              <button
                v-if="ret.status === 'prepared'"
                type="button"
                class="btn-ghost"
                :disabled="busy"
                @click="returnTransition(ret, 'check')"
              >
                Check (checker)
              </button>
              <button
                v-if="ret.status === 'checked'"
                type="button"
                class="btn-primary"
                :disabled="busy"
                @click="returnTransition(ret, 'submit')"
              >
                Submit to BoG
              </button>
              <template v-if="ret.status === 'submitted'">
                <div class="min-w-[200px] flex-1">
                  <label class="field-label" :for="`ack-${ret.id}`">Acknowledgement reference</label>
                  <input :id="`ack-${ret.id}`" v-model="ackRefs[ret.id]" class="field-input" placeholder="BoG acknowledgement ref" />
                </div>
                <button type="button" class="btn-primary" :disabled="busy" @click="returnTransition(ret, 'acknowledge')">
                  Record acknowledgement
                </button>
              </template>
              <button
                type="button"
                class="btn-link"
                :disabled="busy"
                @click="downloadExport(`/api/v1/admin/returns/${ret.id}/export`, `${ret.definitionCode}-${ret.periodStart}.dat`)"
              >
                Download export
              </button>
            </div>
          </div>
        </div>
      </BaseCard>

      <!-- ------------------------------------------------------- privacy operations -->
      <BaseCard class="mb-6 border-red-200 p-5">
        <h2 class="flex items-center gap-2 text-sm font-bold text-ink">
          <AppIcon :icon="Trash2" class="h-4 w-4 text-red-600" /> Privacy operations
        </h2>
        <div class="mt-4 grid gap-6 lg:grid-cols-2">
          <form @submit.prevent="runErasure">
            <h3 class="text-xs font-bold tracking-wide text-ink-faint uppercase">Data-subject erasure</h3>
            <p class="mt-1 text-xs leading-relaxed text-ink-faint">
              Disables the merchant user, deletes their authenticator credential, revokes sessions and
              scrubs their identifiers from the audit trail. Requires an authenticator code. This cannot be undone.
            </p>
            <div class="mt-3 grid gap-3 sm:grid-cols-2">
              <div>
                <label class="field-label" for="eraseMerchant">Merchant ID</label>
                <input id="eraseMerchant" v-model="erasureForm.merchantId" class="field-input font-mono text-[12px]" required />
              </div>
              <div>
                <label class="field-label" for="eraseEmail">Subject email</label>
                <input id="eraseEmail" v-model="erasureForm.email" type="email" class="field-input" required />
              </div>
              <div>
                <label class="field-label" for="eraseReason">Reason</label>
                <input id="eraseReason" v-model="erasureForm.reason" class="field-input" required placeholder="e.g. DSAR-2026-014" />
              </div>
              <div>
                <label class="field-label" for="eraseTotp">Authenticator code</label>
                <input
                  id="eraseTotp"
                  v-model="erasureForm.totpCode"
                  class="field-input"
                  inputmode="numeric"
                  autocomplete="one-time-code"
                  placeholder="Required if TOTP enrolled"
                />
              </div>
            </div>
            <button
              type="submit"
              class="btn-primary btn-danger mt-4"
              :disabled="busy || !erasureForm.merchantId.trim() || !erasureForm.email.trim()"
            >
              Erase subject
            </button>
          </form>

          <div>
            <h3 class="text-xs font-bold tracking-wide text-ink-faint uppercase">Audit retention</h3>
            <p class="mt-1 text-xs leading-relaxed text-ink-faint">
              Scrubs personally identifiable information from audit records older than the configured
              retention horizon (default five years). Records are preserved in redacted form — never deleted.
            </p>
            <button type="button" class="btn-ghost mt-4" :disabled="busy" @click="runRetention">
              Run retention job now
            </button>
          </div>
        </div>
      </BaseCard>
    </template>
  </div>
</template>
