<script setup lang="ts">
import { Copy, KeyRound } from '@lucide/vue'

useHead({ title: 'API keys' })

const toast = useToast()

interface ApiKeyItem {
  id: string
  name: string
  scopes: string[]
  status: string
  createdAt: string
  lastUsedAt: string | null
}

const state = ref<'loading' | 'unavailable' | 'ready'>('loading')
const keys = ref<ApiKeyItem[]>([])
const error = ref('')

const form = reactive({ name: '', scopes: 'payments:read' })
const busy = ref(false)
const issuedSecret = ref('')

async function load() {
  state.value = 'loading'
  error.value = ''
  try {
    keys.value = await apiGet<ApiKeyItem[]>('/api-keys')
    state.value = 'ready'
  } catch (err) {
    const code = (err as { code?: string }).code
    if (code === 'not_implemented') {
      state.value = 'unavailable'
    } else {
      state.value = 'unavailable'
      error.value = friendlyApiMessage(err)
    }
  }
}

async function createKey() {
  busy.value = true
  error.value = ''
  issuedSecret.value = ''
  try {
    const scopes = form.scopes.split(',').map((s) => s.trim()).filter(Boolean)
    const created = await apiPost<ApiKeyItem & { secret?: string }>('/api-keys', {
      name: form.name.trim(),
      scopes,
    })
    if (created.secret) issuedSecret.value = created.secret
    toast.success('API key created', created.secret ? 'Copy the secret now — it is shown once.' : undefined)
    form.name = ''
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

onMounted(() => void load())
</script>

<template>
  <div>
    <PageHeader
      title="API keys"
      description="Programmatic access for integrations. Keys are scoped, hashed at rest and shown once."
    />

    <div v-if="state === 'loading'" class="text-sm text-ink-faint">Checking key service…</div>

    <template v-else-if="state === 'unavailable'">
      <BaseCard class="px-6 py-14 text-center">
        <div class="mx-auto mb-4 flex h-12 w-12 items-center justify-center rounded-full bg-primary-soft text-primary">
          <AppIcon :icon="KeyRound" class="h-6 w-6" />
        </div>
        <p class="text-base font-semibold text-ink">API keys arrive with the FR-8 key program</p>
        <p class="mx-auto mt-2 max-w-md text-sm leading-relaxed text-ink-soft">
          The key endpoints already exist on the API and refuse honestly (501) until scoped key
          issuance lands. Until then, integrate with merchant JWT sessions only — never share
          portal passwords with integrators.
        </p>
        <AlertBanner v-if="error" variant="error" class="mx-auto mt-5 max-w-md text-left" :message="error" />
      </BaseCard>
    </template>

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

      <BaseCard class="p-5">
        <h2 class="text-sm font-bold text-ink">Create key</h2>
        <form class="mt-4 grid gap-4 sm:grid-cols-3" @submit.prevent="createKey">
          <div>
            <label class="field-label" for="keyName">Name</label>
            <input id="keyName" v-model="form.name" class="field-input" placeholder="e.g. Checkout integration" required />
          </div>
          <div>
            <label class="field-label" for="keyScopes">Scopes (comma-separated)</label>
            <input id="keyScopes" v-model="form.scopes" class="field-input" placeholder="payments:read, payouts:create" />
          </div>
          <div class="flex items-end">
            <button type="submit" class="btn-primary w-full" :disabled="busy || !form.name.trim()">
              {{ busy ? 'Creating…' : 'Create key' }}
            </button>
          </div>
        </form>
      </BaseCard>

      <BaseCard class="mt-6 overflow-hidden">
        <div class="overflow-x-auto">
          <table class="data-table min-w-[680px]">
            <thead>
              <tr>
                <th>Name</th>
                <th>Scopes</th>
                <th>Status</th>
                <th>Created</th>
                <th>Last used</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="k in keys" :key="k.id">
                <td class="font-medium">{{ k.name }}</td>
                <td class="text-[13px] text-ink-soft">{{ k.scopes.join(', ') }}</td>
                <td><StatusBadge :status="k.status" /></td>
                <td class="text-[13px] text-ink-soft">{{ k.createdAt }}</td>
                <td class="text-[13px] text-ink-soft">{{ k.lastUsedAt ?? 'Never' }}</td>
              </tr>
              <tr v-if="!keys.length">
                <td colspan="5" class="py-10 text-center text-sm text-ink-faint">No API keys yet.</td>
              </tr>
            </tbody>
          </table>
        </div>
      </BaseCard>
    </template>
  </div>
</template>
