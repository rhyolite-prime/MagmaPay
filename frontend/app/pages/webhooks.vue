<script setup lang="ts">
import { Copy, Play, RefreshCw, RotateCcw, Webhook } from '@lucide/vue'
import { formatDateTime } from '~/utils/format'

useHead({ title: 'Webhooks' })

const toast = useToast()

interface Subscription {
  id: string
  url: string
  description: string
  events: string[]
  status: string
  createdAt: string
}

interface Delivery {
  id: string
  subscriptionId: string
  eventType: string
  status: string
  attempts: number
  lastResponseStatus: number | null
  lastError: string
  nextAttemptAt: string | null
  deliveredAt: string | null
  createdAt: string
}

interface PaginatedDeliveries {
  items: Delivery[]
  nextCursor: { createdAt: string; id: string } | null
}

const EVENT_TYPES = [
  'payment.succeeded',
  'payment.failed',
  'payment.expired',
  'payout.succeeded',
  'payout.failed',
  'transfer.completed',
  'transfer.received',
  'rail_float_low',
]

const subscriptions = ref<Subscription[]>([])
const deliveries = ref<Delivery[]>([])
const loading = ref(true)
const error = ref('')
const busy = ref(false)
const signingSecret = ref('')

const form = reactive({
  url: '',
  description: '',
  allEvents: false,
  events: new Set<string>(['payment.succeeded']),
})

function toggleEvent(event: string, checked: boolean) {
  if (checked) form.events.add(event)
  else form.events.delete(event)
}

async function loadAll() {
  loading.value = true
  error.value = ''
  try {
    subscriptions.value = await apiGet<Subscription[]>('/webhook-subscriptions')
    const page = await apiGet<PaginatedDeliveries>('/webhook-deliveries', { limit: 50 })
    deliveries.value = page.items ?? []
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
  }
}

async function createSubscription() {
  busy.value = true
  error.value = ''
  signingSecret.value = ''
  try {
    const created = await apiPost<Subscription & { signingSecret?: string }>(
      '/webhook-subscriptions',
      {
        url: form.url.trim(),
        description: form.description.trim(),
        events: form.allEvents ? ['*'] : [...form.events],
        status: 'active',
      },
    )
    if (created.signingSecret) signingSecret.value = created.signingSecret
    toast.success('Webhook subscription created', 'Verify requests with the signing secret — shown once.')
    form.url = ''
    form.description = ''
    await loadAll()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function copySecret() {
  try {
    await navigator.clipboard.writeText(signingSecret.value)
    toast.success('Signing secret copied')
  } catch {
    toast.error('Copy failed — select and copy manually')
  }
}

async function setStatus(sub: Subscription, status: 'active' | 'disabled') {
  busy.value = true
  error.value = ''
  try {
    await apiPatch(`/webhook-subscriptions/${sub.id}`, { status })
    toast.success(status === 'active' ? 'Subscription enabled' : 'Subscription disabled')
    await loadAll()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function ping(sub: Subscription) {
  busy.value = true
  error.value = ''
  try {
    await apiPost(`/webhook-subscriptions/${sub.id}/ping`, {})
    toast.success('Ping queued', 'A signed ping event will be delivered shortly.')
    await loadAll()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function replay(delivery: Delivery) {
  busy.value = true
  error.value = ''
  try {
    await apiPost(`/webhook-deliveries/${delivery.id}/replay`, {})
    toast.success('Delivery replay queued')
    await loadAll()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

function subscriptionUrl(id: string) {
  return subscriptions.value.find((s) => s.id === id)?.url ?? id
}

onMounted(() => void loadAll())
</script>

<template>
  <div>
    <PageHeader
      title="Webhooks"
      description="Signed event notifications (HMAC-SHA256) with automatic retries and a delivery history."
    >
      <template #actions>
        <button type="button" class="btn-ghost" :disabled="loading" @click="loadAll">
          <AppIcon :icon="RefreshCw" class="h-4 w-4" /> Refresh
        </button>
      </template>
    </PageHeader>

    <div v-if="loading" class="text-sm text-ink-faint">Loading webhook subscriptions…</div>

    <template v-else>
      <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />
      <AlertBanner
        v-if="signingSecret"
        variant="success"
        class="mb-5"
        title="Signing secret — copy it now, it will not be shown again"
        :message="signingSecret"
      >
        <button type="button" class="btn-link mt-1 inline-flex items-center gap-1" @click="copySecret">
          <AppIcon :icon="Copy" class="h-3.5 w-3.5" /> Copy secret
        </button>
      </AlertBanner>

      <BaseCard class="p-5">
        <h2 class="text-sm font-bold text-ink">New subscription</h2>
        <form class="mt-4 grid gap-4 sm:grid-cols-2" @submit.prevent="createSubscription">
          <div>
            <label class="field-label" for="hookUrl">Endpoint URL</label>
            <input id="hookUrl" v-model="form.url" type="url" class="field-input" placeholder="https://your-server.example/hooks/magmapay" required />
          </div>
          <div>
            <label class="field-label" for="hookDesc">Description (optional)</label>
            <input id="hookDesc" v-model="form.description" class="field-input" placeholder="e.g. Order fulfilment service" />
          </div>
          <div class="sm:col-span-2">
            <span class="field-label">Events</span>
            <label class="mt-2 flex items-center gap-2 text-[13px] text-ink-soft">
              <input v-model="form.allEvents" type="checkbox" />
              All events
            </label>
            <div v-if="!form.allEvents" class="mt-2 flex flex-wrap gap-x-5 gap-y-1.5">
              <label v-for="event in EVENT_TYPES" :key="event" class="flex items-center gap-2 text-[13px] text-ink-soft">
                <input
                  type="checkbox"
                  :checked="form.events.has(event)"
                  @change="toggleEvent(event, ($event.target as HTMLInputElement).checked)"
                />
                <code class="font-mono text-[12px]">{{ event }}</code>
              </label>
            </div>
            <p class="mt-2 text-xs leading-relaxed text-ink-faint">
              Each delivery is signed with the <code class="font-mono">MagmaPay-Signature</code> header
              (<code class="font-mono">t=&lt;unix&gt;,v1=&lt;hmac-sha256&gt;</code>). Failed deliveries retry
              with backoff and dead-letter after 8 attempts.
            </p>
          </div>
          <div class="sm:col-span-2">
            <button
              type="submit"
              class="btn-primary"
              :disabled="busy || !form.url.trim() || (!form.allEvents && form.events.size === 0)"
            >
              <AppIcon :icon="Webhook" class="h-4 w-4" />
              {{ busy ? 'Creating…' : 'Create subscription' }}
            </button>
          </div>
        </form>
      </BaseCard>

      <BaseCard class="mt-6 overflow-hidden">
        <div class="overflow-x-auto">
          <table class="data-table min-w-[780px]">
            <thead>
              <tr>
                <th>Endpoint</th>
                <th>Events</th>
                <th>Status</th>
                <th>Created</th>
                <th class="text-right">Actions</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="sub in subscriptions" :key="sub.id">
                <td>
                  <div class="max-w-[320px] truncate font-medium" :title="sub.url">{{ sub.url }}</div>
                  <div v-if="sub.description" class="text-[12px] text-ink-faint">{{ sub.description }}</div>
                </td>
                <td class="max-w-[220px] text-[12px] text-ink-soft">{{ sub.events.join(', ') }}</td>
                <td><StatusBadge :status="sub.status" /></td>
                <td class="text-[13px] text-ink-soft">{{ formatDateTime(sub.createdAt) }}</td>
                <td class="whitespace-nowrap text-right">
                  <button type="button" class="btn-link mr-3 inline-flex items-center gap-1" :disabled="busy" @click="ping(sub)">
                    <AppIcon :icon="Play" class="h-3.5 w-3.5" /> Ping
                  </button>
                  <button
                    v-if="sub.status === 'active'"
                    type="button"
                    class="btn-link text-red-600"
                    :disabled="busy"
                    @click="setStatus(sub, 'disabled')"
                  >
                    Disable
                  </button>
                  <button
                    v-else
                    type="button"
                    class="btn-link"
                    :disabled="busy"
                    @click="setStatus(sub, 'active')"
                  >
                    Enable
                  </button>
                </td>
              </tr>
              <tr v-if="!subscriptions.length">
                <td colspan="5" class="py-10 text-center text-sm text-ink-faint">No webhook subscriptions yet.</td>
              </tr>
            </tbody>
          </table>
        </div>
      </BaseCard>

      <h2 class="mt-8 mb-3 text-sm font-bold text-ink">Recent deliveries</h2>
      <BaseCard class="overflow-hidden">
        <div class="overflow-x-auto">
          <table class="data-table min-w-[860px]">
            <thead>
              <tr>
                <th>Event</th>
                <th>Endpoint</th>
                <th>Status</th>
                <th>Attempts</th>
                <th>Last response</th>
                <th>Created</th>
                <th class="text-right">Actions</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="d in deliveries" :key="d.id">
                <td><code class="font-mono text-[12px]">{{ d.eventType }}</code></td>
                <td class="max-w-[240px] truncate text-[13px] text-ink-soft" :title="subscriptionUrl(d.subscriptionId)">
                  {{ subscriptionUrl(d.subscriptionId) }}
                </td>
                <td><StatusBadge :status="d.status" /></td>
                <td class="text-[13px] text-ink-soft">{{ d.attempts }}</td>
                <td class="text-[13px] text-ink-soft">
                  <span v-if="d.lastResponseStatus">{{ d.lastResponseStatus }}</span>
                  <span v-else-if="d.lastError" class="text-red-600" :title="d.lastError">transport error</span>
                  <span v-else class="text-ink-faint">—</span>
                </td>
                <td class="text-[13px] text-ink-soft">{{ formatDateTime(d.createdAt) }}</td>
                <td class="text-right">
                  <button type="button" class="btn-link inline-flex items-center gap-1" :disabled="busy" @click="replay(d)">
                    <AppIcon :icon="RotateCcw" class="h-3.5 w-3.5" /> Replay
                  </button>
                </td>
              </tr>
              <tr v-if="!deliveries.length">
                <td colspan="7" class="py-10 text-center text-sm text-ink-faint">No deliveries yet.</td>
              </tr>
            </tbody>
          </table>
        </div>
      </BaseCard>
    </template>
  </div>
</template>
