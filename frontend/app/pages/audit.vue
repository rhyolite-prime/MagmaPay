<script setup lang="ts">
import { ChevronDown, RefreshCw, ScrollText } from '@lucide/vue'
import type { AuditEntry } from '~/types/api'
import { formatDateTime } from '~/utils/format'

useHead({ title: 'System logs' })

const ACTION_LABELS: Record<string, string> = {
  'team.member.create': 'Team member created',
  'team.member.update': 'Team member updated',
  'team.member.totp_reset': 'Team member TOTP reset',
  'auth.password.change': 'Password changed',
  'settlement.policy.create': 'Settlement policy created',
  'settlement.policy.update': 'Settlement policy updated',
  'settlement.batch.released': 'Settlement batch released',
  'settlement.batch.held': 'Settlement batch held',
  'reconciliation.statement.ingest': 'Rail statement ingested',
  'reconciliation.match': 'Reconciliation matching run',
  'reconciliation.break.resolve': 'Reconciliation break resolved',
  'auth.totp.admin_reset': 'Authenticator reset by operator',
  'compliance.screening_list.add': 'Screening entry added',
  'compliance.screening_list.update': 'Screening entry updated',
  'compliance.alert.update': 'Compliance alert updated',
  'merchant.kyc.document.add': 'KYC document submitted',
  'merchant.kyc.document.review': 'KYC document reviewed',
  'merchant.kyc.submit': 'KYC submitted',
  'merchant.kyc.review': 'KYC reviewed',
  'merchant.consent.record': 'Data-processing consent recorded',
  'compliance.monitoring_rule.update': 'Monitoring rule updated',
  'compliance.sar.create': 'SAR case opened',
  'compliance.sar.approve': 'SAR approved',
  'compliance.sar.file': 'SAR filed with FIU',
  'compliance.sar.reject': 'SAR rejected',
  'compliance.sar.export': 'SAR payload exported',
  'compliance.return.generate': 'Regulatory return generated',
  'compliance.return_definition.create': 'Return definition created',
  'compliance.return.check': 'Regulatory return checked',
  'compliance.return.submit': 'Regulatory return submitted',
  'compliance.return.acknowledge': 'Regulatory return acknowledged',
  'compliance.return.reject': 'Regulatory return rejected',
  'compliance.erasure': 'Data subject erased',
  'compliance.audit_retention.run': 'Audit retention job run',
}

const entries = ref<AuditEntry[]>([])
const nextCursor = ref<{ createdAt: string; id: string } | null>(null)
const loading = ref(true)
const loadingMore = ref(false)
const error = ref('')
const actionFilter = ref('')
const expandedId = ref<number | null>(null)

async function loadEntries(reset: boolean) {
  if (reset) {
    loading.value = true
    entries.value = []
    nextCursor.value = null
  } else {
    loadingMore.value = true
  }
  error.value = ''
  try {
    const query: Record<string, string | number | undefined> = { limit: 25 }
    if (actionFilter.value) query.action = actionFilter.value
    if (!reset && nextCursor.value) {
      query.cursor_ts = nextCursor.value.createdAt
      query.cursor_id = nextCursor.value.id
    }
    const res = await apiGet<{ items: AuditEntry[]; nextCursor: { createdAt: string; id: string } | null }>(
      '/audit-log',
      query,
    )
    entries.value = reset ? res.items : [...entries.value, ...res.items]
    nextCursor.value = res.nextCursor
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
    loadingMore.value = false
  }
}

function actorLabel(e: AuditEntry): string {
  if (e.actorType === 'system') return 'System'
  return e.actorEmail || e.actorType
}

function prettyJson(value: unknown): string {
  if (value == null) return '—'
  try {
    return JSON.stringify(value, null, 2)
  } catch {
    return String(value)
  }
}

onMounted(() => loadEntries(true))
</script>

<template>
  <div>
    <PageHeader
      title="System logs"
      description="Append-only audit trail of security- and money-relevant actions. Entries cannot be edited or deleted."
    >
      <template #actions>
        <button type="button" class="btn-ghost" :disabled="loading" @click="loadEntries(true)">
          <AppIcon :icon="RefreshCw" class="h-4 w-4" /> Refresh
        </button>
      </template>
    </PageHeader>

    <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />

    <BaseCard class="overflow-hidden">
      <div class="flex flex-wrap items-center justify-between gap-3 border-b border-line px-5 py-4">
        <h2 class="flex items-center gap-2 font-semibold">
          <AppIcon :icon="ScrollText" class="h-4 w-4 text-brand-700" /> Audit trail
        </h2>
        <input
          v-model="actionFilter"
          class="field-input w-64 py-1.5 text-[13px]"
          placeholder="Filter by action, e.g. settlement.batch"
          @change="loadEntries(true)"
          @keyup.enter="loadEntries(true)"
        />
      </div>
      <div class="overflow-x-auto">
        <table class="data-table min-w-[760px]">
          <thead>
            <tr>
              <th>When</th>
              <th>Actor</th>
              <th>Action</th>
              <th>Entity</th>
              <th class="text-right">Detail</th>
            </tr>
          </thead>
          <tbody>
            <template v-for="e in entries" :key="e.id">
              <tr>
                <td class="whitespace-nowrap text-[13px] text-ink-soft">{{ formatDateTime(e.createdAt) }}</td>
                <td>
                  <p class="font-medium">{{ actorLabel(e) }}</p>
                  <p class="text-xs text-ink-faint">{{ e.actorType }}<span v-if="e.ipAddress"> · {{ e.ipAddress }}</span></p>
                </td>
                <td>
                  <p>{{ ACTION_LABELS[e.action] ?? e.action }}</p>
                  <p class="text-xs text-ink-faint">{{ e.action }}</p>
                </td>
                <td class="text-[13px] text-ink-soft">
                  {{ e.entityType }}
                  <span class="block max-w-[220px] truncate text-xs text-ink-faint" :title="e.entityId">{{ e.entityId }}</span>
                </td>
                <td class="text-right">
                  <button type="button" class="btn-link text-[13px]" @click="expandedId = expandedId === e.id ? null : e.id">
                    {{ expandedId === e.id ? 'Hide' : 'View' }}
                  </button>
                </td>
              </tr>
              <tr v-if="expandedId === e.id">
                <td colspan="5" class="bg-slate-50/70 px-5 py-4">
                  <div class="grid gap-4 md:grid-cols-2">
                    <div>
                      <p class="field-label">Before</p>
                      <pre class="max-h-64 overflow-auto rounded-lg bg-white p-3 text-[12px] leading-relaxed ring-1 ring-line">{{ prettyJson(e.beforeState) }}</pre>
                    </div>
                    <div>
                      <p class="field-label">After</p>
                      <pre class="max-h-64 overflow-auto rounded-lg bg-white p-3 text-[12px] leading-relaxed ring-1 ring-line">{{ prettyJson(e.afterState) }}</pre>
                    </div>
                  </div>
                </td>
              </tr>
            </template>
            <tr v-if="loading">
              <td colspan="5" class="py-10 text-center text-sm text-ink-faint">Loading audit entries…</td>
            </tr>
            <tr v-else-if="!entries.length">
              <td colspan="5" class="py-10 text-center text-sm text-ink-faint">
                No audit entries yet for this filter.
              </td>
            </tr>
          </tbody>
        </table>
      </div>
      <div v-if="nextCursor" class="border-t border-line px-5 py-4 text-center">
        <button type="button" class="btn-ghost" :disabled="loadingMore" @click="loadEntries(false)">
          <AppIcon :icon="ChevronDown" class="h-4 w-4" />
          {{ loadingMore ? 'Loading…' : 'Load more' }}
        </button>
      </div>
    </BaseCard>
  </div>
</template>
