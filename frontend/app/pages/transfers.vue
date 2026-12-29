<script setup lang="ts">
import type { Paginated, TransactionItem, TransferResult, WalletBalance } from '~/types/api'
import { formatDateTime, formatMoney, parseMajorToMinor } from '~/utils/format'

useHead({ title: 'Internal transfers' })

const toast = useToast()
const wallets = ref<WalletBalance[]>([])
const recent = ref<TransactionItem[]>([])
const loading = ref(true)
const error = ref('')

const form = reactive({
  fromWalletId: '',
  toWalletId: '',
  amount: '',
  feeBps: '0',
})
const formError = ref('')
const confirmOpen = ref(false)
const submitting = ref(false)
const pendingKey = ref('')

const fromWallet = computed(() => wallets.value.find((w) => w.walletId === form.fromWalletId))
const feeMinor = computed(() => {
  const amount = parseMajorToMinor(form.amount) ?? 0
  const bps = Number(form.feeBps) || 0
  return Math.min(Math.floor((amount * bps + 5000) / 10000), amount)
})

async function load() {
  loading.value = true
  error.value = ''
  const [walletRes, recentRes] = await Promise.allSettled([
    apiGet<WalletBalance[]>('/balance'),
    apiGet<Paginated<TransactionItem>>('/transactions', { type: 'transfer', limit: 10 }),
  ])
  if (walletRes.status === 'fulfilled') {
    wallets.value = walletRes.value
    if (!form.fromWalletId && walletRes.value.length) {
      form.fromWalletId =
        (walletRes.value.find((w) => w.currency === 'GHS') ?? walletRes.value[0]!).walletId
    }
  } else {
    error.value = friendlyApiMessage(walletRes.reason)
  }
  if (recentRes.status === 'fulfilled') recent.value = recentRes.value.items
  loading.value = false
}

function validate(): string {
  if (!form.fromWalletId) return 'Select the source wallet.'
  const to = form.toWalletId.trim()
  if (!to) return 'Enter the destination wallet ID.'
  if (!/^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$/.test(to))
    return 'Destination wallet ID must be a UUID.'
  if (to === form.fromWalletId) return 'Source and destination wallets must differ.'
  const amount = parseMajorToMinor(form.amount)
  if (amount === null || amount <= 0) return 'Enter an amount greater than zero.'
  const bps = Number(form.feeBps)
  if (!Number.isInteger(bps) || bps < 0 || bps > 10000) return 'Fee must be between 0 and 10000 basis points.'
  return ''
}

function openConfirm() {
  formError.value = validate()
  if (formError.value) return
  if (!pendingKey.value) pendingKey.value = newIdempotencyKey()
  confirmOpen.value = true
}

async function submit() {
  if (submitting.value || !fromWallet.value) return
  submitting.value = true
  formError.value = ''
  try {
    const result = await apiPost<TransferResult>(
      '/ledger/transfers',
      {
        fromWalletId: form.fromWalletId,
        toWalletId: form.toWalletId.trim(),
        amountMinor: parseMajorToMinor(form.amount),
        feeBps: Number(form.feeBps) || 0,
        currency: fromWallet.value.currency,
      },
      pendingKey.value,
    )
    confirmOpen.value = false
    pendingKey.value = ''
    toast.success(
      result.replayed ? 'Transfer already submitted' : 'Transfer complete',
      `${formatMoney(Number(parseMajorToMinor(form.amount)), fromWallet.value.currency)} sent. New balance ${formatMoney(result.fromAvailableAfterMinor, fromWallet.value.currency)}.`,
    )
    form.amount = ''
    form.toWalletId = ''
    await load()
  } catch (err) {
    formError.value = friendlyApiMessage(err)
  } finally {
    submitting.value = false
  }
}

onMounted(() => void load())
</script>

<template>
  <div>
    <PageHeader
      title="Internal transfers"
      description="Move funds instantly between MagmaPay wallets — no rail fees unless you set one."
    />

    <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />

    <div class="grid gap-6 xl:grid-cols-5">
      <BaseCard class="p-5 xl:col-span-3">
        <h2 class="text-sm font-bold text-ink">New transfer</h2>
        <form class="mt-4 grid gap-4 sm:grid-cols-2" @submit.prevent="openConfirm">
          <div>
            <label class="field-label" for="fromWallet">From wallet</label>
            <select id="fromWallet" v-model="form.fromWalletId" class="field-input">
              <option v-for="w in wallets" :key="w.walletId" :value="w.walletId">
                {{ w.currency }} — {{ formatMoney(w.availableMinor, w.currency) }} available
              </option>
            </select>
          </div>
          <div>
            <label class="field-label" for="toWallet">To wallet ID</label>
            <input id="toWallet" v-model="form.toWalletId" class="field-input font-mono text-[13px]" autocomplete="off" placeholder="00000000-0000-0000-0000-000000000000" />
            <p class="field-hint">The receiving merchant’s wallet UUID (shared with you out of band).</p>
          </div>
          <div>
            <label class="field-label" for="amount">Amount ({{ fromWallet?.currency ?? 'GHS' }})</label>
            <input id="amount" v-model="form.amount" class="field-input tnum" inputmode="decimal" placeholder="0.00" required />
          </div>
          <div>
            <label class="field-label" for="feeBps">Fee (basis points)</label>
            <input id="feeBps" v-model="form.feeBps" class="field-input tnum" inputmode="numeric" placeholder="0" />
            <p class="field-hint">100 bps = 1%. Charged to your wallet on top of the amount. 0 = free.</p>
          </div>
          <div class="sm:col-span-2">
            <AlertBanner v-if="formError" variant="error" :message="formError" />
            <button type="submit" class="btn-primary w-full sm:w-auto">Review transfer</button>
          </div>
        </form>
      </BaseCard>

      <BaseCard class="p-5 xl:col-span-2">
        <h2 class="text-sm font-bold text-ink">How it settles</h2>
        <ul class="mt-3 list-disc space-y-2 pl-5 text-sm leading-relaxed text-ink-soft">
          <li>Credit and debit post immediately; both wallets update before the page refreshes.</li>
          <li>Re-submitting with the same idempotency key replays the original result instead of moving money twice.</li>
          <li>An optional fee (basis points) is deducted from your wallet in addition to the principal.</li>
          <li>Mistakes are corrected with a reversal from your finance team — they cannot be edited in place.</li>
        </ul>
        <div v-if="wallets.length" class="mt-5 space-y-2">
          <p class="text-xs font-semibold uppercase tracking-wide text-ink-faint">Your wallets</p>
          <div v-for="w in wallets" :key="w.walletId" class="rounded-lg border border-line px-3.5 py-2.5">
            <p class="text-sm font-semibold text-ink">{{ w.currency }} · {{ formatMoney(w.availableMinor, w.currency) }}</p>
            <p class="break-all font-mono text-[11px] text-ink-faint">{{ w.walletId }}</p>
          </div>
        </div>
      </BaseCard>
    </div>

    <BaseCard class="mt-6 overflow-hidden">
      <div class="px-5 pt-5">
        <h2 class="text-sm font-bold text-ink">Recent transfers</h2>
      </div>
      <div class="mt-3 overflow-x-auto">
        <table class="data-table min-w-[680px]">
          <thead>
            <tr>
              <th>Date</th>
              <th>From</th>
              <th>To</th>
              <th>Status</th>
              <th class="text-right">Amount</th>
              <th class="text-right">Fee</th>
            </tr>
          </thead>
          <tbody>
            <tr v-for="t in recent" :key="t.id">
              <td class="whitespace-nowrap text-[13px] text-ink-soft">{{ formatDateTime(t.createdAt) }}</td>
              <td class="font-mono text-[12px] text-ink-soft">{{ t.fromWalletId?.slice(0, 8) }}…</td>
              <td class="font-mono text-[12px] text-ink-soft">{{ t.toWalletId?.slice(0, 8) }}…</td>
              <td><StatusBadge :status="t.status" /></td>
              <td class="tnum whitespace-nowrap text-right font-semibold">{{ formatMoney(t.amountMinor, t.currency) }}</td>
              <td class="tnum whitespace-nowrap text-right text-ink-soft">{{ formatMoney(t.feeMinor, t.currency) }}</td>
            </tr>
            <tr v-if="loading">
              <td colspan="6" class="py-10 text-center text-sm text-ink-faint">Loading transfers…</td>
            </tr>
            <tr v-else-if="!recent.length">
              <td colspan="6" class="py-10 text-center text-sm text-ink-faint">No internal transfers yet.</td>
            </tr>
          </tbody>
        </table>
      </div>
    </BaseCard>

    <ConfirmDialog
      :open="confirmOpen"
      title="Confirm transfer"
      confirm-label="Send transfer"
      :busy="submitting"
      @cancel="confirmOpen = false; pendingKey = ''"
      @confirm="submit"
    >
      <dl class="mt-3 space-y-2 text-sm">
        <div class="flex justify-between"><dt class="text-ink-faint">Amount</dt><dd class="tnum font-bold text-ink">{{ formatMoney(parseMajorToMinor(form.amount) ?? 0, fromWallet?.currency) }}</dd></div>
        <div class="flex justify-between"><dt class="text-ink-faint">Fee</dt><dd class="tnum font-medium text-ink">{{ formatMoney(feeMinor, fromWallet?.currency) }} ({{ form.feeBps || 0 }} bps)</dd></div>
        <div class="flex justify-between"><dt class="text-ink-faint">Total debit</dt><dd class="tnum font-bold text-ink">{{ formatMoney((parseMajorToMinor(form.amount) ?? 0) + feeMinor, fromWallet?.currency) }}</dd></div>
        <div class="flex justify-between gap-4"><dt class="shrink-0 text-ink-faint">To wallet</dt><dd class="break-all text-right font-mono text-[12px] text-ink">{{ form.toWalletId }}</dd></div>
      </dl>
      <p class="mt-3 text-xs text-ink-faint">Posts immediately. You cannot edit a transfer after sending; corrections go through a reversal.</p>
    </ConfirmDialog>
  </div>
</template>
