<script setup lang="ts">
import { Copy, KeyRound, RefreshCw, ShieldCheck, Trash2 } from '@lucide/vue'
import { formatDateTime } from '~/utils/format'

useHead({ title: 'API keys' })

const toast = useToast()

interface ApiKeyItem {
  id: string
  name: string
  kind: string
  environment: string
  keyPrefix: string
  keyLast4: string
  scopes: string[]
  status: string
  rateLimitPerMinute: number
  expiresAt: string | null
  lastUsedAt: string | null
  createdAt: string
}

const ALL_SCOPES = [
  { group: 'Read', scopes: ['read:transactions', 'read:payments', 'read:payouts', 'read:balance', 'read:dashboard', 'read:statements', 'read:settlements', 'read:beneficiaries', 'read:gateways', 'read:webhooks', 'read:audit', 'read:reports'] },
  { group: 'Write', scopes: ['write:payments', 'write:payouts', 'write:transfers', 'write:beneficiaries'] },
  { group: 'Webhooks & ERP', scopes: ['manage:webhooks', 'erp:read', 'erp:export', 'erp:manage'] },
]

const WRITE_LIKE = (s: string) => s.startsWith('write:') || s.startsWith('manage:') || s === 'erp:manage'

const state = ref<'loading' | 'ready'>('loading')
const keys = ref<ApiKeyItem[]>([])
const error = ref('')
const busy = ref(false)
const issuedSecret = ref('')

const form = reactive({
  name: '',
  kind: 'secret',
  environment: 'sandbox',
  scopes: new Set<string>(['read:balance']),
  rateLimitPerMinute: 600,
  expiresAt: '',
  totpCode: '',
})

function scopeDisabled(scope: string) {
  return form.kind === 'publishable' && WRITE_LIKE(scope)
}

function toggleScope(scope: string, checked: boolean) {
  if (checked) form.scopes.add(scope)
  else form.scopes.delete(scope)
}

watch(
  () => form.kind,
  (kind) => {
    if (kind === 'publishable') {
      for (const s of [...form.scopes]) {
        if (WRITE_LIKE(s)) form.scopes.delete(s)
      }
    }
  },
)

async function load() {
  state.value = 'loading'
  error.value = ''
  try {
    keys.value = await apiGet<ApiKeyItem[]>('/api-keys')
    state.value = 'ready'
  } catch (err) {
    state.value = 'ready'
    error.value = friendlyApiMessage(err)
  }
}

async function createKey() {
  busy.value = true
  error.value = ''
  issuedSecret.value = ''
  try {
    const body: Record<string, unknown> = {
      name: form.name.trim(),
      kind: form.kind,
      environment: form.environment,
      scopes: [...form.scopes],
      rateLimitPerMinute: Number(form.rateLimitPerMinute) || 600,
    }
    if (form.expiresAt) body.expiresAt = new Date(form.expiresAt).toISOString()
    if (form.totpCode.trim()) body.totpCode = form.totpCode.trim()
    const created = await apiPost<ApiKeyItem & { secret?: string }>('/api-keys', body)
    if (created.secret) issuedSecret.value = created.secret
    toast.success(
      'API key created',
      created.secret ? 'Copy the secret now — it is shown once.' : undefined,
    )
    form.name = ''
    form.totpCode = ''
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function copySecret() {
  try {
    await navigator.clipboard.writeText(issuedSecret.value)
    toast.success('Secret copied')
  } catch {
    toast.error('Copy failed — select and copy manually')
  }
}

// Step-up confirmation for rotate / revoke (required when TOTP enrolled).
const pending = reactive<{ key: ApiKeyItem | null; action: 'rotate' | 'revoke'; code: string }>({
  key: null,
  action: 'revoke',
  code: '',
})

function askStepUp(key: ApiKeyItem, action: 'rotate' | 'revoke') {
  pending.key = key
  pending.action = action
  pending.code = ''
  error.value = ''
}

async function confirmStepUp() {
  if (!pending.key) return
  busy.value = true
  error.value = ''
  issuedSecret.value = ''
  const body: Record<string, unknown> = {}
  if (pending.code.trim()) body.totpCode = pending.code.trim()
  try {
    if (pending.action === 'rotate') {
      const rotated = await apiPost<ApiKeyItem & { secret?: string }>(
        `/api-keys/${pending.key.id}/rotate`,
        body,
      )
      if (rotated.secret) issuedSecret.value = rotated.secret
      toast.success('Key rotated', 'The old secret stops working immediately. Copy the new one now.')
    } else {
      await apiFetch(`/api-keys/${pending.key.id}`, { method: 'DELETE', body })
      toast.success('API key revoked')
    }
    pending.key = null
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

function kindLabel(k: ApiKeyItem) {
  return k.kind === 'publishable' ? 'Publishable' : 'Secret'
}

onMounted(() => void load())
</script>

<template>
  <div>
    <PageHeader
      title="API keys"
      description="Programmatic access for integrations. Keys are scoped, hashed at rest and shown once."
    />

    <div v-if="state === 'loading'" class="text-sm text-ink-faint">Loading keys…</div>

    <template v-else>
      <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />
      <AlertBanner
        v-if="issuedSecret"
        variant="success"
        class="mb-5"
        title="New API key secret — copy it now, it will not be shown again"
        :message="issuedSecret"
      >
        <button type="button" class="btn-link mt-1 inline-flex items-center gap-1" @click="copySecret">
          <AppIcon :icon="Copy" class="h-3.5 w-3.5" /> Copy secret
        </button>
      </AlertBanner>

      <BaseCard
        v-if="pending.key"
        class="mb-6 border-amber-200 bg-amber-50 p-5"
      >
        <div class="flex items-start gap-3">
          <AppIcon :icon="ShieldCheck" class="mt-0.5 h-5 w-5 text-amber-600" />
          <div class="flex-1">
            <p class="text-sm font-bold text-ink">
              {{ pending.action === 'rotate' ? 'Rotate' : 'Revoke' }} key “{{ pending.key.name }}”
            </p>
            <p class="mt-1 text-[13px] text-ink-soft">
              Confirm with your authenticator code
              <span v-if="pending.action === 'rotate'">
                — a fresh secret will be issued and the old one stops working immediately</span
              ><span v-else> — the key stops working immediately and cannot be restored</span>.
            </p>
            <form class="mt-3 flex max-w-md items-end gap-3" @submit.prevent="confirmStepUp">
              <div class="flex-1">
                <label class="field-label" for="stepUpCode">Authenticator code</label>
                <input
                  id="stepUpCode"
                  v-model="pending.code"
                  class="field-input"
                  inputmode="numeric"
                  autocomplete="one-time-code"
                  placeholder="6-digit code"
                />
              </div>
              <button type="submit" class="btn-primary" :disabled="busy">
                {{ busy ? 'Working…' : pending.action === 'rotate' ? 'Rotate key' : 'Revoke key' }}
              </button>
              <button type="button" class="btn-link" @click="pending.key = null">Cancel</button>
            </form>
          </div>
        </div>
      </BaseCard>

      <BaseCard class="p-5">
        <h2 class="text-sm font-bold text-ink">Create key</h2>
        <form class="mt-4 grid gap-4 sm:grid-cols-3" @submit.prevent="createKey">
          <div>
            <label class="field-label" for="keyName">Name</label>
            <input id="keyName" v-model="form.name" class="field-input" placeholder="e.g. Checkout integration" required />
          </div>
          <div>
            <label class="field-label" for="keyKind">Kind</label>
            <select id="keyKind" v-model="form.kind" class="field-input">
              <option value="secret">Secret (server-side, full scoped access)</option>
              <option value="publishable">Publishable (read-only, browser-safe)</option>
            </select>
          </div>
          <div>
            <label class="field-label" for="keyEnv">Environment</label>
            <select id="keyEnv" v-model="form.environment" class="field-input">
              <option value="sandbox">Sandbox</option>
              <option value="live">Live</option>
            </select>
          </div>
          <div>
            <label class="field-label" for="keyRate">Rate limit (requests/min)</label>
            <input id="keyRate" v-model.number="form.rateLimitPerMinute" type="number" min="1" max="100000" class="field-input" />
          </div>
          <div>
            <label class="field-label" for="keyExpiry">Expires (optional)</label>
            <input id="keyExpiry" v-model="form.expiresAt" type="datetime-local" class="field-input" />
          </div>
          <div>
            <label class="field-label" for="keyTotp">Authenticator code</label>
            <input
              id="keyTotp"
              v-model="form.totpCode"
              class="field-input"
              inputmode="numeric"
              autocomplete="one-time-code"
              placeholder="Required if TOTP is enrolled"
            />
          </div>
          <div class="sm:col-span-3">
            <span class="field-label">Scopes</span>
            <div class="mt-2 grid gap-3 sm:grid-cols-3">
              <div v-for="group in ALL_SCOPES" :key="group.group">
                <p class="mb-1.5 text-xs font-semibold tracking-wide text-ink-faint uppercase">{{ group.group }}</p>
                <label
                  v-for="scope in group.scopes"
                  :key="scope"
                  class="flex items-center gap-2 py-0.5 text-[13px]"
                  :class="scopeDisabled(scope) ? 'text-ink-faint line-through' : 'text-ink-soft'"
                >
                  <input
                    type="checkbox"
                    :checked="form.scopes.has(scope)"
                    :disabled="scopeDisabled(scope)"
                    @change="toggleScope(scope, ($event.target as HTMLInputElement).checked)"
                  />
                  <code class="font-mono text-[12px]">{{ scope }}</code>
                </label>
              </div>
            </div>
            <p class="mt-2 text-xs leading-relaxed text-ink-faint">
              Publishable keys are read-only — write scopes are disabled. Creating, rotating and
              revoking keys requires an admin role and an authenticator code when TOTP is enrolled.
            </p>
          </div>
          <div class="sm:col-span-3">
            <button type="submit" class="btn-primary" :disabled="busy || !form.name.trim() || form.scopes.size === 0">
              <AppIcon :icon="KeyRound" class="h-4 w-4" />
              {{ busy ? 'Creating…' : 'Create key' }}
            </button>
          </div>
        </form>
      </BaseCard>

      <BaseCard class="mt-6 overflow-hidden">
        <div class="overflow-x-auto">
          <table class="data-table min-w-[860px]">
            <thead>
              <tr>
                <th>Name</th>
                <th>Type</th>
                <th>Scopes</th>
                <th>Rate limit</th>
                <th>Status</th>
                <th>Created</th>
                <th>Last used</th>
                <th class="text-right">Actions</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="k in keys" :key="k.id">
                <td>
                  <div class="font-medium">{{ k.name }}</div>
                  <div class="font-mono text-[11px] text-ink-faint">{{ k.keyPrefix }}••••{{ k.keyLast4 }}</div>
                </td>
                <td class="text-[13px] text-ink-soft">
                  {{ kindLabel(k) }}
                  <span class="text-ink-faint">· {{ k.environment }}</span>
                </td>
                <td class="max-w-[240px] text-[12px] text-ink-soft">{{ k.scopes.join(', ') }}</td>
                <td class="text-[13px] text-ink-soft">{{ k.rateLimitPerMinute }}/min</td>
                <td><StatusBadge :status="k.status" /></td>
                <td class="text-[13px] text-ink-soft">{{ formatDateTime(k.createdAt) }}</td>
                <td class="text-[13px] text-ink-soft">{{ k.lastUsedAt ? formatDateTime(k.lastUsedAt) : 'Never' }}</td>
                <td class="whitespace-nowrap text-right">
                  <template v-if="k.status === 'active'">
                    <button type="button" class="btn-link mr-3 inline-flex items-center gap-1" @click="askStepUp(k, 'rotate')">
                      <AppIcon :icon="RefreshCw" class="h-3.5 w-3.5" /> Rotate
                    </button>
                    <button type="button" class="btn-link inline-flex items-center gap-1 text-red-600" @click="askStepUp(k, 'revoke')">
                      <AppIcon :icon="Trash2" class="h-3.5 w-3.5" /> Revoke
                    </button>
                  </template>
                  <span v-else class="text-[13px] text-ink-faint">—</span>
                </td>
              </tr>
              <tr v-if="!keys.length">
                <td colspan="8" class="py-10 text-center text-sm text-ink-faint">No API keys yet.</td>
              </tr>
            </tbody>
          </table>
        </div>
      </BaseCard>
    </template>
  </div>
</template>
