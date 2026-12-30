<script setup lang="ts">
import { BadgeCheck, FileUp, Send } from '@lucide/vue'
import { formatDateTime } from '~/utils/format'

useHead({ title: 'Verification & KYC' })

const toast = useToast()
const route = useRoute()
const { identity } = usePortalSession()

interface RequiredDoc {
  docType: string
  present: boolean
  approved: boolean
}

interface KycDocument {
  id: string
  merchantId: string
  docType: string
  documentRef: string
  status: string
  reviewNote: string
  createdAt: string
  reviewedAt: string | null
}

interface Consent {
  version: string
  givenAt: string
  givenBy: string
}

interface KycSummary {
  merchantId: string
  tier: string
  kycStatus: string
  riskLevel: string
  requiredDocuments: RequiredDoc[]
  documents: KycDocument[]
  consent: Consent | null
}

const DOC_TYPES = [
  'national_id',
  'passport',
  'business_registration',
  'tax_certificate',
  'director_id',
  'proof_of_address',
  'beneficial_owner_id',
  'other',
]

const state = ref<'loading' | 'ready'>('loading')
const error = ref('')
const busy = ref(false)
const summary = ref<KycSummary | null>(null)

// Platform users inspect any merchant via ?merchant_id=…; merchants are
// scoped to their own organisation by the backend.
const merchantId = computed(() => {
  const q = route.query.merchant_id
  if (typeof q === 'string' && q) return q
  return identity.value?.merchantId ?? ''
})
const isPlatform = computed(() => identity.value?.realm === 'platform')

const form = reactive({ docType: 'national_id', documentRef: '' })
const reviewNote = reactive<Record<string, string>>({})

const docLabel = (d: string) => d.replace(/_/g, ' ')

async function load() {
  state.value = 'loading'
  error.value = ''
  try {
    summary.value = await apiGet<KycSummary>(
      '/compliance/kyc',
      merchantId.value ? { merchant_id: merchantId.value } : undefined,
    )
    state.value = 'ready'
  } catch (err) {
    state.value = 'ready'
    error.value = friendlyApiMessage(err)
  }
}

async function addDocument() {
  busy.value = true
  error.value = ''
  try {
    await apiPost('/compliance/kyc/documents', {
      merchantId: merchantId.value,
      docType: form.docType,
      documentRef: form.documentRef.trim(),
    })
    toast.success('Document submitted for review')
    form.documentRef = ''
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function reviewDocument(doc: KycDocument, decision: 'approved' | 'rejected') {
  busy.value = true
  error.value = ''
  try {
    await apiPost(`/compliance/kyc/documents/${doc.id}/review`, {
      decision,
      note: reviewNote[doc.id]?.trim() || undefined,
    })
    toast.success('Document reviewed', `${docLabel(doc.docType)} marked ${decision}`)
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function submitKyc() {
  busy.value = true
  error.value = ''
  try {
    await apiPost('/compliance/kyc/submit', { merchantId: merchantId.value })
    toast.success('KYC submitted', 'Our compliance team will review your documents.')
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function reviewMerchant(decision: string) {
  busy.value = true
  error.value = ''
  try {
    await apiPost('/compliance/kyc/review', {
      merchantId: merchantId.value,
      decision,
      riskLevel: summary.value?.riskLevel ?? 'low',
    })
    toast.success('KYC updated', `Merchant KYC is now ${decision}`)
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function recordConsent() {
  busy.value = true
  error.value = ''
  try {
    await apiPost('/compliance/consent', {
      merchantId: merchantId.value,
      version: '2026-1',
    })
    toast.success('Consent recorded')
    await load()
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

onMounted(() => void load())
</script>

<template>
  <div>
    <PageHeader
      title="Verification & KYC"
      description="Identity verification status, supporting documents and data-processing consent (FR-16.1)."
    />

    <div v-if="state === 'loading'" class="text-sm text-ink-faint">Loading verification status…</div>

    <template v-else>
      <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />
      <AlertBanner
        v-if="summary && summary.kycStatus !== 'approved'"
        variant="info"
        class="mb-5"
        title="Verification incomplete"
        :message="`Current status: ${summary.kycStatus.replace(/_/g, ' ')}. Transactions are limited until KYC is approved; rejected or suspended KYC blocks payouts entirely.`"
      />

      <div v-if="summary" class="space-y-6">
        <BaseCard class="p-5">
          <div class="flex flex-wrap items-center gap-3">
            <AppIcon :icon="BadgeCheck" class="h-5 w-5 text-emerald-600" />
            <h2 class="text-sm font-bold text-ink">Verification status</h2>
            <StatusBadge :status="summary.kycStatus" />
            <span class="text-xs text-ink-faint">
              Tier: {{ summary.tier.replace(/_/g, ' ') }} · Risk: {{ summary.riskLevel }}
            </span>
          </div>

          <div class="mt-4 grid gap-2 sm:grid-cols-2">
            <div
              v-for="req in summary.requiredDocuments"
              :key="req.docType"
              class="flex items-center justify-between rounded-lg border border-line px-3 py-2"
            >
              <span class="text-sm capitalize text-ink">{{ docLabel(req.docType) }}</span>
              <span
                class="text-xs font-semibold"
                :class="req.approved ? 'text-emerald-600' : req.present ? 'text-amber-600' : 'text-ink-faint'"
              >
                {{ req.approved ? 'Approved' : req.present ? 'Submitted — in review' : 'Missing' }}
              </span>
            </div>
          </div>

          <div class="mt-4 flex flex-wrap gap-2">
            <button
              v-if="!isPlatform && summary.kycStatus !== 'approved' && summary.kycStatus !== 'submitted'"
              type="button"
              class="btn-primary"
              :disabled="busy"
              @click="submitKyc"
            >
              <AppIcon :icon="Send" class="h-4 w-4" />
              {{ busy ? 'Submitting…' : 'Submit for review' }}
            </button>
            <button
              v-if="!summary.consent"
              type="button"
              class="btn-ghost"
              :disabled="busy"
              @click="recordConsent"
            >
              Record data-processing consent
            </button>
            <span v-else class="self-center text-xs text-ink-faint">
              Consent v{{ summary.consent.version }} recorded {{ formatDateTime(summary.consent.givenAt) }}
            </span>
          </div>

          <div v-if="isPlatform" class="mt-4 flex flex-wrap items-center gap-2 border-t border-line pt-4">
            <span class="text-xs font-semibold tracking-wide text-ink-faint uppercase">Compliance review</span>
            <button type="button" class="btn-ghost" :disabled="busy" @click="reviewMerchant('under_review')">
              Move to under review
            </button>
            <button type="button" class="btn-primary" :disabled="busy" @click="reviewMerchant('approved')">
              Approve KYC
            </button>
            <button type="button" class="btn-primary btn-danger" :disabled="busy" @click="reviewMerchant('rejected')">
              Reject KYC
            </button>
          </div>
        </BaseCard>

        <BaseCard v-if="!isPlatform" class="p-5">
          <h2 class="text-sm font-bold text-ink">Submit a document</h2>
          <form class="mt-4 grid gap-4 sm:grid-cols-3" @submit.prevent="addDocument">
            <div>
              <label class="field-label" for="docType">Document type</label>
              <select id="docType" v-model="form.docType" class="field-input">
                <option v-for="d in DOC_TYPES" :key="d" :value="d">{{ docLabel(d) }}</option>
              </select>
            </div>
            <div class="sm:col-span-2">
              <label class="field-label" for="docRef">Document reference</label>
              <input
                id="docRef"
                v-model="form.documentRef"
                class="field-input"
                placeholder="Vault reference or document ID, e.g. doc://kycco/passport-1"
                required
              />
            </div>
            <div class="sm:col-span-3">
              <button type="submit" class="btn-primary" :disabled="busy || !form.documentRef.trim()">
                <AppIcon :icon="FileUp" class="h-4 w-4" />
                {{ busy ? 'Uploading…' : 'Submit document' }}
              </button>
            </div>
          </form>
        </BaseCard>

        <BaseCard class="p-5">
          <h2 class="text-sm font-bold text-ink">Documents</h2>
          <div v-if="!summary.documents.length" class="mt-3 text-sm text-ink-soft">
            No documents submitted yet.
          </div>
          <div v-else class="mt-3 divide-y divide-line">
            <div v-for="doc in summary.documents" :key="doc.id" class="py-3">
              <div class="flex flex-wrap items-center gap-2">
                <span class="text-sm font-medium capitalize text-ink">{{ docLabel(doc.docType) }}</span>
                <StatusBadge :status="doc.status" />
                <code class="font-mono text-[12px] text-ink-faint">{{ doc.documentRef }}</code>
                <span class="ml-auto text-xs text-ink-faint">{{ formatDateTime(doc.createdAt) }}</span>
              </div>
              <p v-if="doc.reviewNote" class="mt-1 text-xs text-ink-soft">Review note: {{ doc.reviewNote }}</p>
              <div v-if="isPlatform && doc.status === 'pending'" class="mt-2 flex flex-wrap items-end gap-2">
                <div class="min-w-[220px] flex-1">
                  <label class="field-label" :for="`note-${doc.id}`">Review note (optional)</label>
                  <input :id="`note-${doc.id}`" v-model="reviewNote[doc.id]" class="field-input" />
                </div>
                <button type="button" class="btn-primary" :disabled="busy" @click="reviewDocument(doc, 'approved')">
                  Approve
                </button>
                <button type="button" class="btn-primary btn-danger" :disabled="busy" @click="reviewDocument(doc, 'rejected')">
                  Reject
                </button>
              </div>
            </div>
          </div>
        </BaseCard>
      </div>
    </template>
  </div>
</template>
