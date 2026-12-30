<script setup lang="ts">
import { Blocks, Download, RefreshCw, Upload } from '@lucide/vue'
import { formatDateTime, todayIsoDate } from '~/utils/format'

useHead({ title: 'ERP integrations' })

const toast = useToast()

interface ErpConnection {
  id: string
  provider: string
  name: string
  baseUrl: string
  apiKeyRef: string
  status: string
  fieldMapping: Record<string, string> | null
  lastSyncAt: string | null
  createdAt: string
}

const PROVIDERS = ['generic', 'odoo', 'quickbooks', 'sage'] as const

const connections = ref<ErpConnection[]>([])
const loading = ref(true)
const error = ref('')
const busy = ref(false)
const lastResult = ref('')

const form = reactive({
  provider: 'odoo',
  name: '',
  baseUrl: '',
  apiKeyRef: '',
  fieldMappingText: '',
})

const windowForm = reactive({
  from: todayIsoDate(-29),
  to: todayIsoDate(),
  provider: '',
  format: 'json',
})

const windowBody = () => ({ from: windowForm.from, to: windowForm.to })

async function load() {
  loading.value = true
  error.value = ''
  try {
    connections.value = await apiGet<ErpConnection[]>('/erp/connections')
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
  }
}

async function createConnection() {
  busy.value = true
  error.value = ''
  try {
    const body: Record<string, unknown> = {
      provider: form.provider,
      name: form.name.trim(),
      baseUrl: form.baseUrl.trim(),
      apiKeyRef: form.apiKeyRef.trim(),
      status: 'active',
    }
    const mappingText = form.fieldMappingText.trim()
    if (mappingText) {
      let parsed: unknown
      try {
        parsed = JSON.parse(mappingText)
      } catch {
        error.value = 'Field mapping must be valid JSON, e.g. {"reference": "ref"}.'
        return
      }
      if (typeof parsed !== 'object' || parsed === null || Array.isArray(parsed)) {
        error.value = 'Field mapping must be a JSON object.'
        return
      }
      body.fieldMapping = parsed
    }
    await apiPost('/erp/connections', body)
    toast.success('ERP connection created')
    form.name = ''
    form.baseUrl = ''
    form.apiKeyRef = ''
    form.fieldMappingText = ''
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function setStatus(conn: ErpConnection, status: 'active' | 'disabled') {
  busy.value = true
  error.value = ''
  try {
    await apiPatch(`/erp/connections/${conn.id}`, { status })
    toast.success(status === 'active' ? 'Connection enabled' : 'Connection disabled')
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function pullSync(conn: ErpConnection) {
  busy.value = true
  error.value = ''
  lastResult.value = ''
  try {
    const res = await apiPost<{ recordCount: number; provider: string }>(
      `/erp/connections/${conn.id}/sync`,
      windowBody(),
    )
    lastResult.value = `Pulled ${res.recordCount} record(s) from “${conn.name}” (${res.provider}) for ${windowForm.from} → ${windowForm.to}.`
    toast.success('Pull sync complete', `${res.recordCount} record(s) mapped.`)
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function pushSync(conn: ErpConnection) {
  busy.value = true
  error.value = ''
  lastResult.value = ''
  try {
    const res = await apiPost<{ recordCount: number; httpStatus?: number }>(
      `/erp/connections/${conn.id}/push`,
      windowBody(),
    )
    lastResult.value = `Pushed ${res.recordCount} record(s) to “${conn.name}” (HTTP ${res.httpStatus ?? '—'}).`
    toast.success('Push complete', `${res.recordCount} record(s) delivered.`)
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function downloadExport() {
  error.value = ''
  const qs = new URLSearchParams({
    format: windowForm.format,
    from: windowForm.from,
    to: windowForm.to,
  })
  if (windowForm.provider) qs.set('provider', windowForm.provider)
  try {
    const resp = await fetch(`/api/v1/erp/export?${qs.toString()}`, {
      credentials: 'same-origin',
    })
    if (resp.status === 401) {
      await navigateTo('/login')
      return
    }
    if (!resp.ok) {
      const body = (await resp.json().catch(() => null)) as {
        error?: { message?: string }
      } | null
      error.value = body?.error?.message || 'Export failed. Please try again.'
      return
    }
    const blob = await resp.blob()
    const ext = windowForm.format === 'json' ? 'json' : 'csv'
    const url = URL.createObjectURL(blob)
    const a = document.createElement('a')
    a.href = url
    a.download = `magmapay-erp-${windowForm.format}-${windowForm.from}-${windowForm.to}.${ext}`
    document.body.appendChild(a)
    a.click()
    a.remove()
    URL.revokeObjectURL(url)
    toast.success('Export downloaded')
  } catch {
    error.value = 'Export failed. Please try again.'
  }
}

const providerLabel = (provider: string) =>
  ({ generic: 'Generic', odoo: 'Odoo', quickbooks: 'QuickBooks', sage: 'Sage' })[provider] ?? provider

onMounted(() => void load())
</script>

<template>
  <div>
    <PageHeader
      title="ERP integrations"
      description="Sync transactions to Odoo, QuickBooks, Sage or any generic ERP endpoint — with your own field mapping."
    >
      <template #actions>
        <button type="button" class="btn-ghost" :disabled="loading" @click="load">
          <AppIcon :icon="RefreshCw" class="h-4 w-4" /> Refresh
        </button>
      </template>
    </PageHeader>

    <div v-if="loading" class="text-sm text-ink-faint">Loading ERP connections…</div>

    <template v-else>
      <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />
      <AlertBanner v-if="lastResult" variant="success" class="mb-5" :message="lastResult" />

      <BaseCard class="p-5">
        <h2 class="text-sm font-bold text-ink">New connection</h2>
        <form class="mt-4 grid gap-4 sm:grid-cols-3" @submit.prevent="createConnection">
          <div>
            <label class="field-label" for="erpProvider">Provider</label>
            <select id="erpProvider" v-model="form.provider" class="field-input">
              <option value="generic">Generic (JSON/CSV)</option>
              <option value="odoo">Odoo</option>
              <option value="quickbooks">QuickBooks</option>
              <option value="sage">Sage</option>
            </select>
          </div>
          <div>
            <label class="field-label" for="erpName">Name</label>
            <input id="erpName" v-model="form.name" class="field-input" placeholder="e.g. Odoo production" required />
          </div>
          <div>
            <label class="field-label" for="erpBaseUrl">Endpoint base URL</label>
            <input id="erpBaseUrl" v-model="form.baseUrl" type="url" class="field-input" placeholder="https://erp.example.com/magmapay" />
          </div>
          <div>
            <label class="field-label" for="erpApiKeyRef">API key reference (optional)</label>
            <input id="erpApiKeyRef" v-model="form.apiKeyRef" class="field-input" placeholder="vault://erp/odoo-prod" />
          </div>
          <div class="sm:col-span-2">
            <label class="field-label" for="erpMapping">Field mapping (optional JSON)</label>
            <input
              id="erpMapping"
              v-model="form.fieldMappingText"
              class="field-input font-mono text-[13px]"
              placeholder='{"reference": "ref", "amount_minor": "amt"}'
            />
          </div>
          <div class="sm:col-span-3">
            <button type="submit" class="btn-primary" :disabled="busy || !form.name.trim()">
              <AppIcon :icon="Blocks" class="h-4 w-4" />
              {{ busy ? 'Creating…' : 'Create connection' }}
            </button>
          </div>
        </form>
      </BaseCard>

      <BaseCard class="mt-6 p-5">
        <h2 class="text-sm font-bold text-ink">Sync window & export</h2>
        <div class="mt-4 grid gap-4 sm:grid-cols-4">
          <div>
            <label class="field-label" for="winFrom">From</label>
            <input id="winFrom" v-model="windowForm.from" type="date" class="field-input" />
          </div>
          <div>
            <label class="field-label" for="winTo">To</label>
            <input id="winTo" v-model="windowForm.to" type="date" class="field-input" />
          </div>
          <div>
            <label class="field-label" for="expProvider">Export provider</label>
            <select id="expProvider" v-model="windowForm.provider" class="field-input">
              <option value="">Generic</option>
              <option v-for="p in PROVIDERS" :key="p" :value="p">{{ providerLabel(p) }}</option>
            </select>
          </div>
          <div>
            <label class="field-label" for="expFormat">Export format</label>
            <div class="flex gap-2">
              <select id="expFormat" v-model="windowForm.format" class="field-input flex-1">
                <option value="json">JSON records</option>
                <option value="csv">CSV records</option>
                <option value="gl">GL journal (CSV)</option>
              </select>
              <button type="button" class="btn-primary" @click="downloadExport">
                <AppIcon :icon="Download" class="h-4 w-4" /> Export
              </button>
            </div>
          </div>
        </div>
        <p class="mt-3 text-xs leading-relaxed text-ink-faint">
          Sync and export cover succeeded inflows and payouts in the window.
          GL export emits balanced double-entry lines (bank, revenue, payouts, fees).
        </p>
      </BaseCard>

      <BaseCard class="mt-6 overflow-hidden">
        <div class="overflow-x-auto">
          <table class="data-table min-w-[820px]">
            <thead>
              <tr>
                <th>Connection</th>
                <th>Provider</th>
                <th>Endpoint</th>
                <th>Status</th>
                <th>Last sync</th>
                <th class="text-right">Actions</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="conn in connections" :key="conn.id">
                <td class="font-medium">{{ conn.name }}</td>
                <td class="text-[13px] text-ink-soft">{{ providerLabel(conn.provider) }}</td>
                <td class="max-w-[260px] truncate text-[13px] text-ink-soft" :title="conn.baseUrl">{{ conn.baseUrl || '—' }}</td>
                <td><StatusBadge :status="conn.status" /></td>
                <td class="text-[13px] text-ink-soft">{{ conn.lastSyncAt ? formatDateTime(conn.lastSyncAt) : 'Never' }}</td>
                <td class="whitespace-nowrap text-right">
                  <button type="button" class="btn-link mr-3 inline-flex items-center gap-1" :disabled="busy || conn.status !== 'active'" @click="pullSync(conn)">
                    <AppIcon :icon="Download" class="h-3.5 w-3.5" /> Pull
                  </button>
                  <button type="button" class="btn-link mr-3 inline-flex items-center gap-1" :disabled="busy || conn.status !== 'active' || !conn.baseUrl" @click="pushSync(conn)">
                    <AppIcon :icon="Upload" class="h-3.5 w-3.5" /> Push
                  </button>
                  <button
                    v-if="conn.status === 'active'"
                    type="button"
                    class="btn-link inline-flex items-center gap-1 text-red-600"
                    :disabled="busy"
                    @click="setStatus(conn, 'disabled')"
                  >
                    Disable
                  </button>
                  <button
                    v-else
                    type="button"
                    class="btn-link inline-flex items-center gap-1"
                    :disabled="busy"
                    @click="setStatus(conn, 'active')"
                  >
                    Enable
                  </button>
                </td>
              </tr>
              <tr v-if="!connections.length">
                <td colspan="6" class="py-10 text-center text-sm text-ink-faint">No ERP connections yet.</td>
              </tr>
            </tbody>
          </table>
        </div>
      </BaseCard>
    </template>
  </div>
</template>
