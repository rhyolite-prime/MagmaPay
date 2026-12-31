<script setup lang="ts">
import { ChevronDown, Plus, Trash2 } from '@lucide/vue'
import type { Beneficiary, Paginated, PayoutItem, Rail, WalletBalance } from '~/types/api'
import { formatDate, formatMoney, parseMajorToMinor } from '~/utils/format'

useHead({ title: 'Payouts' })

const toast = useToast()

// ---- lists ---------------------------------------------------------------
const payouts = ref<PayoutItem[]>([])
const nextCursor = ref<{ createdAt: string; id: string } | null>(null)
const beneficiaries = ref<Beneficiary[]>([])
const rails = ref<Rail[]>([])
const wallets = ref<WalletBalance[]>([])
const loading = ref(true)
const loadingMore = ref(false)
const error = ref('')

const pendingCount = computed(() => payouts.value.filter((p) => p.status === 'pending' || p.status === 'processing').length)

async function loadPayouts(reset: boolean) {
  if (reset) {
    loading.value = true
    payouts.value = []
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
    const page = await apiGet<Paginated<PayoutItem>>('/payouts', query)
    payouts.value = reset ? page.items : [...payouts.value, ...page.items]
    nextCursor.value = page.nextCursor
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
    loadingMore.value = false
  }
}

async function loadAux() {
  const [ben, railList, walletList] = await Promise.allSettled([
    apiGet<Paginated<Beneficiary>>('/beneficiaries', { limit: 50 }),
    apiGet<Rail[]>('/gateways'),
    apiGet<WalletBalance[]>('/balance'),
  ])
  if (ben.status === 'fulfilled') beneficiaries.value = ben.value.items
  if (railList.status === 'fulfilled') {
    rails.value = railList.value.filter(
      (r) => r.capabilities.includes('payout_wallet') || r.capabilities.includes('payout_bank'),
    )
  }
  if (walletList.status === 'fulfilled') {
    wallets.value = walletList.value
    if (!form.currency && walletList.value.length) {
      form.currency = walletList.value.find((w) => w.currency === 'GHS')?.currency ?? walletList.value[0]!.currency
    }
  }
}

// ---- create form -----------------------------------------------------------
const form = reactive({
  amount: '',
  beneficiaryId: '',
  name: '',
  destinationType: 'wallet',
  destinationRef: '',
  network: '',
  bankCode: '',
  railPreference: '',
  currency: '',
})
const formError = ref('')
const confirmOpen = ref(false)
const submitting = ref(false)
const pendingKey = ref('')

function applyBeneficiary(id: string) {
  const ben = beneficiaries.value.find((b) => b.id === id)
  if (!ben) return
  form.name = ben.name
  form.destinationType = ben.type
  form.destinationRef = ben.destinationRef
  form.network = ben.network
  form.bankCode = ben.bankCode
}

function validate(): string {
  if (parseMajorToMinor(form.amount) === null || (parseMajorToMinor(form.amount) ?? 0) <= 0)
    return 'Enter an amount greater than zero.'
  if (!form.beneficiaryId && !form.name.trim()) return 'Enter the beneficiary name.'
  if (!form.beneficiaryId && !form.destinationRef.trim())
    return 'Enter the destination account number or mobile money number.'
  if (form.destinationType === 'bank' && !form.beneficiaryId && !form.bankCode.trim())
    return 'Enter the bank code for this payout.'
  return ''
}

function openConfirm() {
  const problem = validate()
  formError.value = problem
  if (problem) return
  if (!pendingKey.value) pendingKey.value = newIdempotencyKey()
  confirmOpen.value = true
}

async function submitPayout() {
  if (submitting.value) return
  submitting.value = true
  formError.value = ''
  try {
    const body: Record<string, unknown> = {
      amountMinor: parseMajorToMinor(form.amount),
      currency: form.currency || undefined,
      destinationType: form.destinationType,
      destinationRef: form.destinationRef.trim(),
      beneficiaryName: form.name.trim(),
      network: form.destinationType === 'wallet' ? form.network || undefined : undefined,
      bankCode: form.destinationType === 'bank' ? form.bankCode.trim() || undefined : undefined,
      railPreference: form.railPreference || undefined,
      beneficiaryId: form.beneficiaryId || undefined,
    }
    const result = await apiPost<{ payout: PayoutItem; replayed: boolean }>(
      '/payouts',
      body,
      pendingKey.value,
    )
    confirmOpen.value = false
    pendingKey.value = ''
    toast.success(
      result.replayed ? 'Payout already submitted' : 'Payout submitted',
      `Status: ${result.payout.status}. Funds are reserved from your wallet.`,
    )
    form.amount = ''
    await loadPayouts(true)
  } catch (err) {
    formError.value = friendlyApiMessage(err)
  } finally {
    submitting.value = false
  }
}

function destinationLabel(p: PayoutItem): string {
  const parts = [p.destinationType, p.network, p.bankCode].filter(Boolean)
  return parts.join(' · ') || '—'
}

// ---- add beneficiary ---------------------------------------------------------
const benForm = reactive({ alias: '', name: '', type: 'wallet', destinationRef: '', network: '', bankCode: '' })
const benError = ref('')
const benBusy = ref(false)
const benFormOpen = ref(false)

async function addBeneficiary() {
  benError.value = ''
  if (!benForm.name.trim() || !benForm.destinationRef.trim()) {
    benError.value = 'Name and destination are required.'
    return
  }
  benBusy.value = true
  try {
    const created = await apiPost<Beneficiary>('/beneficiaries', {
      alias: benForm.alias.trim() || undefined,
      name: benForm.name.trim(),
      type: benForm.type,
      destinationRef: benForm.destinationRef.trim(),
      network: benForm.type === 'wallet' ? benForm.network || undefined : undefined,
      bankCode: benForm.type === 'bank' ? benForm.bankCode.trim() || undefined : undefined,
    })
    beneficiaries.value = [created, ...beneficiaries.value]
    benFormOpen.value = false
    benForm.alias = benForm.name = benForm.destinationRef = benForm.network = benForm.bankCode = ''
    toast.success('Beneficiary saved', created.alias || created.name)
  } catch (err) {
    benError.value = friendlyApiMessage(err)
  } finally {
    benBusy.value = false
  }
}

const disableTarget = ref<Beneficiary | null>(null)
async function disableBeneficiary() {
  const target = disableTarget.value
  if (!target) return
  try {
    await apiFetch(`/beneficiaries/${target.id}`, { method: 'DELETE' })
    beneficiaries.value = beneficiaries.value.filter((b) => b.id !== target.id)
    if (form.beneficiaryId === target.id) form.beneficiaryId = ''
    toast.success('Beneficiary disabled')
  } catch (err) {
    toast.error('Could not disable beneficiary', friendlyApiMessage(err))
  } finally {
    disableTarget.value = null
  }
}

onMounted(() => {
  void loadPayouts(true)
  void loadAux()
})
</script>

<template>
  <div>
    <PageHeader
      title="Payouts"
      description="Pay beneficiaries by mobile money or bank. Amounts and fees are reserved atomically and tracked to confirmation."
    />

    <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />

    <div class="grid gap-6 xl:grid-cols-5">
      <!-- Create payout -->
      <BaseCard class="p-5 xl:col-span-3">
        <h2 class="text-sm font-bold text-ink">New payout</h2>
        <form class="mt-4 grid gap-4 sm:grid-cols-2" @submit.prevent="openConfirm">
          <div class="sm:col-span-2">
            <label class="field-label" for="amount">Amount ({{ form.currency || 'GHS' }})</label>
            <input id="amount" v-model="form.amount" class="field-input tnum" inputmode="decimal" placeholder="0.00" required />
          </div>

          <div class="sm:col-span-2">
            <label class="field-label" for="savedBeneficiary">Saved beneficiary <span class="font-normal text-ink-faint">(optional)</span></label>
            <select id="savedBeneficiary" v-model="form.beneficiaryId" class="field-input" @change="applyBeneficiary(form.beneficiaryId)">
              <option value="">Enter manually</option>
              <option v-for="b in beneficiaries" :key="b.id" :value="b.id">
                {{ b.alias || b.name }} — {{ b.destinationRef }}
              </option>
            </select>
          </div>

          <div>
            <label class="field-label" for="benName">Beneficiary name</label>
            <input id="benName" v-model="form.name" class="field-input" autocomplete="off" placeholder="Full name on the account" />
          </div>
          <div>
            <label class="field-label" for="destType">Destination</label>
            <select id="destType" v-model="form.destinationType" class="field-input">
              <option value="wallet">Mobile money wallet</option>
              <option value="bank">Bank account</option>
            </select>
          </div>

          <div :class="form.destinationType === 'wallet' ? '' : 'sm:col-span-2'">
            <label class="field-label" for="destRef">
              {{ form.destinationType === 'wallet' ? 'Mobile money number' : 'Account number' }}
            </label>
            <input id="destRef" v-model="form.destinationRef" class="field-input" inputmode="text" autocomplete="off" :placeholder="form.destinationType === 'wallet' ? 'e.g. 0244123456' : 'Account number'" />
          </div>
          <div v-if="form.destinationType === 'wallet'">
            <label class="field-label" for="network">Network <span class="font-normal text-ink-faint">(auto if blank)</span></label>
            <select id="network" v-model="form.network" class="field-input">
              <option value="">Auto-detect</option>
              <option value="mtn">MTN MoMo</option>
              <option value="vodafone">Telecel (Vodafone)</option>
              <option value="airteltigo">AT (AirtelTigo)</option>
            </select>
          </div>
          <div v-if="form.destinationType === 'bank'">
            <label class="field-label" for="bankCode">Bank code</label>
            <input id="bankCode" v-model="form.bankCode" class="field-input" autocomplete="off" placeholder="Provider bank code" />
          </div>

          <div>
            <label class="field-label" for="rail">Rail <span class="font-normal text-ink-faint">(auto if blank)</span></label>
            <select id="rail" v-model="form.railPreference" class="field-input">
              <option value="">Best available rail</option>
              <option v-for="r in rails" :key="r.id" :value="r.id">{{ r.name }}</option>
            </select>
          </div>
          <div>
            <label class="field-label" for="currency">Currency</label>
            <select id="currency" v-model="form.currency" class="field-input">
              <option v-for="w in wallets" :key="w.walletId" :value="w.currency">
                {{ w.currency }} — {{ formatMoney(w.availableMinor, w.currency) }} available
              </option>
              <option v-if="!wallets.length" value="GHS">GHS</option>
            </select>
          </div>

          <div class="sm:col-span-2">
            <AlertBanner v-if="formError" variant="error" :message="formError" />
            <button type="submit" class="btn-primary w-full sm:w-auto">Review payout</button>
            <p class="field-hint">The rail fee is calculated on submission and reserved with the amount. Limits are enforced before anything moves.</p>
          </div>
        </form>
      </BaseCard>

      <!-- Saved beneficiaries -->
      <BaseCard class="p-5 xl:col-span-2">
        <div class="flex items-center justify-between">
          <h2 class="text-sm font-bold text-ink">Saved beneficiaries</h2>
          <button type="button" class="btn-link inline-flex items-center gap-1" @click="benFormOpen = !benFormOpen">
            <AppIcon :icon="Plus" class="h-3.5 w-3.5" /> Add
          </button>
        </div>

        <form v-if="benFormOpen" class="mt-4 space-y-3 rounded-lg border border-line bg-canvas p-3.5" @submit.prevent="addBeneficiary">
          <div>
            <label class="field-label" for="ben-alias">Alias <span class="font-normal text-ink-faint">(optional)</span></label>
            <input id="ben-alias" v-model="benForm.alias" class="field-input" placeholder="e.g. Payroll — Ama" />
          </div>
          <div>
            <label class="field-label" for="ben-name">Name</label>
            <input id="ben-name" v-model="benForm.name" class="field-input" placeholder="Full name" />
          </div>
          <div>
            <label class="field-label" for="ben-type">Type</label>
            <select id="ben-type" v-model="benForm.type" class="field-input">
              <option value="wallet">Mobile money</option>
              <option value="bank">Bank account</option>
            </select>
          </div>
          <div>
            <label class="field-label" for="ben-ref">{{ benForm.type === 'wallet' ? 'Mobile money number' : 'Account number' }}</label>
            <input id="ben-ref" v-model="benForm.destinationRef" class="field-input" />
          </div>
          <div v-if="benForm.type === 'wallet'">
            <label class="field-label" for="ben-net">Network</label>
            <select id="ben-net" v-model="benForm.network" class="field-input">
              <option value="">Auto-detect</option>
              <option value="mtn">MTN MoMo</option>
              <option value="vodafone">Telecel (Vodafone)</option>
              <option value="airteltigo">AT (AirtelTigo)</option>
            </select>
          </div>
          <div v-else>
            <label class="field-label" for="ben-bank">Bank code</label>
            <input id="ben-bank" v-model="benForm.bankCode" class="field-input" />
          </div>
          <AlertBanner v-if="benError" variant="error" :message="benError" />
          <button type="submit" class="btn-primary w-full" :disabled="benBusy">
            {{ benBusy ? 'Saving…' : 'Save beneficiary' }}
          </button>
        </form>

        <ul class="mt-4 divide-y divide-line">
          <li v-for="b in beneficiaries" :key="b.id" class="flex items-center justify-between gap-3 py-3">
            <div class="min-w-0">
              <p class="truncate text-sm font-medium text-ink">{{ b.alias || b.name }}</p>
              <p class="truncate text-xs text-ink-faint">
                {{ b.type }} · {{ b.destinationRef }}<span v-if="b.network"> · {{ b.network }}</span><span v-if="b.bankCode"> · {{ b.bankCode }}</span>
              </p>
            </div>
            <div class="flex shrink-0 items-center gap-2">
              <button type="button" class="btn-link" @click="form.beneficiaryId = b.id; applyBeneficiary(b.id)">Use</button>
              <button
                type="button"
                class="rounded p-1.5 text-ink-faint transition hover:text-red-600"
                :aria-label="`Disable ${b.alias || b.name}`"
                @click="disableTarget = b"
              >
                <AppIcon :icon="Trash2" class="h-4 w-4" />
              </button>
            </div>
          </li>
          <li v-if="!beneficiaries.length" class="py-6 text-center text-sm text-ink-faint">
            No saved beneficiaries yet.
          </li>
        </ul>
      </BaseCard>
    </div>

    <!-- Payout history -->
    <BaseCard class="mt-6 overflow-hidden">
      <div class="flex items-center justify-between px-5 pt-5">
        <h2 class="text-sm font-bold text-ink">Payout history</h2>
        <span v-if="pendingCount" class="text-xs font-medium text-amber-700">{{ pendingCount }} in flight</span>
      </div>
      <div class="mt-3 overflow-x-auto">
        <table class="data-table min-w-[760px]">
          <thead>
            <tr>
              <th>Date</th>
              <th>Beneficiary</th>
              <th>Rail</th>
              <th>Attempts</th>
              <th>Status</th>
              <th class="text-right">Amount</th>
              <th class="text-right">Fee</th>
            </tr>
          </thead>
          <tbody>
            <tr v-for="p in payouts" :key="p.id">
              <td class="whitespace-nowrap text-[13px] text-ink-soft">{{ formatDate(p.createdAt) }}</td>
              <td>
                <p class="font-medium">{{ p.beneficiaryName ?? '—' }}</p>
                <p class="text-xs text-ink-faint">{{ destinationLabel(p) }}<span v-if="p.destinationRef"> · {{ p.destinationRef }}</span></p>
                <p v-if="p.failureCode" class="text-xs text-red-600">{{ p.failureCode }}</p>
              </td>
              <td class="text-[13px] text-ink-soft">{{ p.railId ?? '—' }}</td>
              <td class="tnum">{{ p.payoutAttempts }}</td>
              <td><StatusBadge :status="p.status" /></td>
              <td class="tnum whitespace-nowrap text-right font-semibold">{{ formatMoney(p.amountMinor, p.currency) }}</td>
              <td class="tnum whitespace-nowrap text-right text-ink-soft">{{ formatMoney(p.feeMinor, p.currency) }}</td>
            </tr>
            <tr v-if="loading">
              <td colspan="7" class="py-10 text-center text-sm text-ink-faint">Loading payouts…</td>
            </tr>
            <tr v-else-if="!payouts.length">
              <td colspan="7" class="py-10 text-center text-sm text-ink-faint">No payouts yet. Your first payout will appear here.</td>
            </tr>
          </tbody>
        </table>
      </div>
      <div v-if="nextCursor" class="border-t border-line px-5 py-4 text-center">
        <button type="button" class="btn-ghost" :disabled="loadingMore" @click="loadPayouts(false)">
          <AppIcon :icon="ChevronDown" class="h-4 w-4" />
          {{ loadingMore ? 'Loading…' : 'Load more' }}
        </button>
      </div>
    </BaseCard>

    <ConfirmDialog
      :open="confirmOpen"
      title="Confirm payout"
      confirm-label="Send payout"
      :busy="submitting"
      @cancel="confirmOpen = false; pendingKey = ''"
      @confirm="submitPayout"
    >
      <dl class="mt-3 space-y-2 text-sm">
        <div class="flex justify-between"><dt class="text-ink-faint">Amount</dt><dd class="tnum font-bold text-ink">{{ formatMoney(parseMajorToMinor(form.amount) ?? 0, form.currency || 'GHS') }}</dd></div>
        <div class="flex justify-between"><dt class="text-ink-faint">To</dt><dd class="font-medium text-ink">{{ form.name }}</dd></div>
        <div class="flex justify-between"><dt class="text-ink-faint">Destination</dt><dd class="font-medium text-ink">{{ form.destinationRef }}</dd></div>
        <div class="flex justify-between"><dt class="text-ink-faint">Type</dt><dd class="font-medium text-ink">{{ form.destinationType === 'wallet' ? 'Mobile money' : 'Bank account' }}</dd></div>
        <div class="flex justify-between"><dt class="text-ink-faint">Rail</dt><dd class="font-medium text-ink">{{ form.railPreference || 'Best available' }}</dd></div>
      </dl>
      <p class="mt-3 text-xs text-ink-faint">The rail fee is calculated and reserved with the amount on submission. This cannot be undone once the rail accepts it.</p>
    </ConfirmDialog>

    <ConfirmDialog
      :open="disableTarget !== null"
      title="Disable beneficiary?"
      :description="disableTarget ? `${disableTarget.alias || disableTarget.name} (${disableTarget.destinationRef}) will no longer be available for payouts.` : ''"
      confirm-label="Disable"
      danger
      @cancel="disableTarget = null"
      @confirm="disableBeneficiary"
    />
  </div>
</template>
