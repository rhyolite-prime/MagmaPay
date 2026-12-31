<script setup lang="ts">
definePageMeta({ layout: 'auth' })
useHead({ title: 'Sign in' })

// Merchant portal sign-in (Phase 1 API, BusinessDesk auth pattern):
// step 1 = Merchant Code + email + password; step 2 = TOTP code.
// The browser only calls same-origin BFF endpoints (/api/auth/*); the JWT
// lives in an HttpOnly cookie set by the BFF. Only the merchant code is
// remembered in this browser (never password, JWT or challenge id).
interface LoginChallenge {
  requiresTwoFactorAuth: boolean
  challengeId?: string
  expiresIn?: number
  enrollmentRequired?: boolean
  secret?: string
  issuer?: string
  accountLabel?: string
}

const router = useRouter()
const form = reactive({ merchantCode: '', email: '', password: '' })
const step = ref<'credentials' | 'totp'>('credentials')
const challenge = ref<LoginChallenge | null>(null)
const code = ref('')
const busy = ref(false)
const error = ref('')

onMounted(() => {
  form.merchantCode = localStorage.getItem('magmapay.merchantCode') ?? ''
})
watch(
  () => form.merchantCode,
  (value) => {
    if (value) localStorage.setItem('magmapay.merchantCode', value)
    else localStorage.removeItem('magmapay.merchantCode')
  },
)

const otpauthUri = computed(() => {
  const c = challenge.value
  if (!c?.secret) return ''
  const label = `${c.issuer ?? 'MagmaPay'}:${c.accountLabel ?? form.email}`
  const params = new URLSearchParams({ secret: c.secret })
  if (c.issuer) params.set('issuer', c.issuer)
  return `otpauth://totp/${encodeURIComponent(label)}?${params.toString()}`
})

const groupedSecret = computed(() => {
  const secret = challenge.value?.secret ?? ''
  return secret.replace(/(.{4})/g, '$1 ').trim()
})

// Enrollment QR (first sign-in only): rendered client-side from the
// otpauth URI; the secret itself never leaves this page's memory.
const qrDataUrl = ref('')
watch(otpauthUri, async (uri) => {
  qrDataUrl.value = ''
  if (!uri || !import.meta.client) return
  try {
    const { default: QRCode } = await import('qrcode')
    qrDataUrl.value = await QRCode.toDataURL(uri, { width: 224, margin: 1 })
  } catch {
    qrDataUrl.value = ''
  }
})

// Challenge countdown (backend TTL is 300s): when it lapses the challenge
// is dead server-side too, so bounce back to credentials with a message.
const secondsLeft = ref(0)
let countdownTimer: ReturnType<typeof setInterval> | null = null

function stopCountdown() {
  if (countdownTimer) {
    clearInterval(countdownTimer)
    countdownTimer = null
  }
}

function startCountdown(seconds: number) {
  stopCountdown()
  secondsLeft.value = seconds
  countdownTimer = setInterval(() => {
    secondsLeft.value -= 1
    if (secondsLeft.value <= 0) {
      stopCountdown()
      error.value = 'That sign-in attempt expired. Please sign in again.'
      backToCredentials(true)
    }
  }, 1000)
}

const countdownLabel = computed(() => {
  const total = Math.max(0, secondsLeft.value)
  const mm = Math.floor(total / 60)
  const ss = String(total % 60).padStart(2, '0')
  return `${mm}:${ss}`
})

onBeforeUnmount(stopCountdown)

function friendlyError(err: unknown): string {
  const data = (err as { data?: { error?: { code?: string; message?: string } } })?.data
  const codeValue = data?.error?.code
  const messages: Record<string, string> = {
    invalid_credentials: 'Email, merchant code or password did not match.',
    invalid_totp_code: 'That authenticator code was not accepted. Try the current code.',
    totp_challenge_expired: 'That sign-in attempt expired. Please sign in again.',
    too_many_attempts: 'Too many attempts. Sign in again in a few minutes.',
    rate_limited: 'Too many attempts. Please wait a few minutes and try again.',
    auth_unavailable: 'Sign-in is temporarily unavailable. Please try again shortly.',
  }
  return (codeValue && messages[codeValue]) || data?.error?.message || 'Sign-in failed. Please try again.'
}

async function submitCredentials() {
  busy.value = true
  error.value = ''
  const password = form.password
  form.password = ''
  try {
    const res = await $fetch<{ data: LoginChallenge }>('/api/auth/login', {
      method: 'POST',
      body: { merchantCode: form.merchantCode, email: form.email, password },
    })
    if (res.data?.requiresTwoFactorAuth) {
      challenge.value = res.data
      step.value = 'totp'
      startCountdown(res.data.expiresIn ?? 300)
    } else {
      await router.push('/')
    }
  } catch (err) {
    error.value = friendlyError(err)
  } finally {
    busy.value = false
  }
}

async function submitCode() {
  if (!challenge.value?.challengeId) return
  busy.value = true
  error.value = ''
  try {
    await $fetch('/api/auth/verify-totp', {
      method: 'POST',
      body: { challengeId: challenge.value.challengeId, code: code.value },
    })
    await router.push('/')
  } catch (err) {
    error.value = friendlyError(err)
    code.value = ''
  } finally {
    busy.value = false
  }
}

function backToCredentials(keepError = false) {
  stopCountdown()
  secondsLeft.value = 0
  step.value = 'credentials'
  challenge.value = null
  code.value = ''
  if (!keepError) error.value = ''
}
</script>

<template>
  <div>
    <h1 class="text-2xl font-bold tracking-tight text-ink">Sign in to MagmaPay</h1>
    <p class="mt-1.5 text-sm text-ink-soft">
      Merchant portal access is protected by TOTP two-factor authentication.
    </p>

    <form v-if="step === 'credentials'" class="mt-6 space-y-4" @submit.prevent="submitCredentials">
      <div>
        <label for="merchantCode" class="mb-1.5 block text-sm font-medium text-ink">Merchant Code</label>
        <input
          id="merchantCode"
          v-model="form.merchantCode"
          type="text"
          autocomplete="organization"
          placeholder="e.g. acme-gh"
          required
          class="w-full rounded-lg border border-line bg-surface px-3.5 py-2.5 text-sm text-ink placeholder:text-ink-faint focus:border-primary focus:outline-none focus:ring-2 focus:ring-primary/20"
        />
      </div>
      <div>
        <label for="email" class="mb-1.5 block text-sm font-medium text-ink">Work email</label>
        <input
          id="email"
          v-model="form.email"
          type="email"
          autocomplete="username"
          placeholder="you@company.com"
          required
          class="w-full rounded-lg border border-line bg-surface px-3.5 py-2.5 text-sm text-ink placeholder:text-ink-faint focus:border-primary focus:outline-none focus:ring-2 focus:ring-primary/20"
        />
      </div>
      <div>
        <label for="password" class="mb-1.5 block text-sm font-medium text-ink">Password</label>
        <input
          id="password"
          v-model="form.password"
          type="password"
          autocomplete="current-password"
          placeholder="••••••••"
          required
          class="w-full rounded-lg border border-line bg-surface px-3.5 py-2.5 text-sm text-ink placeholder:text-ink-faint focus:border-primary focus:outline-none focus:ring-2 focus:ring-primary/20"
        />
      </div>

      <button
        type="submit"
        :disabled="busy"
        class="w-full rounded-lg py-2.5 text-sm font-semibold text-white shadow-sm transition hover:opacity-90 disabled:cursor-not-allowed disabled:opacity-60"
        style="background: var(--brand-primary)"
      >
        {{ busy ? 'Signing in…' : 'Continue' }}
      </button>
    </form>

    <form v-else class="mt-6 space-y-4" @submit.prevent="submitCode">
      <div v-if="challenge?.enrollmentRequired" class="rounded-lg border border-line bg-surface px-3.5 py-3 text-xs leading-relaxed text-ink-soft">
        <p class="font-semibold text-ink">Set up your authenticator app</p>
        <p class="mt-1">
          Scan the QR code with your authenticator app (issuer:
          <span class="font-mono">{{ challenge.issuer }}</span>), then enter the 6-digit code it
          shows. This secret is shown only once — finish setup within
          <span class="font-semibold text-ink">{{ countdownLabel }}</span>.
        </p>
        <div v-if="qrDataUrl" class="mt-3 flex justify-center">
          <img :src="qrDataUrl" alt="Authenticator enrollment QR code" class="h-44 w-44 rounded-lg border border-line bg-white p-1" />
        </div>
        <p class="mt-3">
          Can't scan it? Enter this key manually:
        </p>
        <p class="mt-1 font-mono text-sm tracking-wider text-ink">{{ groupedSecret }}</p>
      </div>

      <div>
        <label for="totpCode" class="mb-1.5 block text-sm font-medium text-ink">Authenticator code</label>
        <input
          id="totpCode"
          v-model="code"
          type="text"
          inputmode="numeric"
          autocomplete="one-time-code"
          pattern="[0-9]*"
          maxlength="6"
          placeholder="123456"
          required
          class="w-full rounded-lg border border-line bg-surface px-3.5 py-2.5 text-center text-lg tracking-[0.3em] text-ink placeholder:text-ink-faint focus:border-primary focus:outline-none focus:ring-2 focus:ring-primary/20"
        />
      </div>

      <p class="text-center text-[11px] text-ink-faint">
        Code expires in <span class="font-semibold text-ink-soft">{{ countdownLabel }}</span>
      </p>

      <button
        type="submit"
        :disabled="busy || code.length !== 6"
        class="w-full rounded-lg py-2.5 text-sm font-semibold text-white shadow-sm transition hover:opacity-90 disabled:cursor-not-allowed disabled:opacity-60"
        style="background: var(--brand-primary)"
      >
        {{ busy ? 'Verifying…' : 'Verify and sign in' }}
      </button>
      <button
        type="button"
        class="w-full text-center text-xs font-medium text-ink-soft underline-offset-2 hover:underline"
        @click="backToCredentials()"
      >
        Back to sign-in
      </button>
    </form>

    <p v-if="error" class="mt-4 rounded-lg border border-red-200 bg-red-50 px-3.5 py-3 text-xs leading-relaxed text-red-800">
      {{ error }}
    </p>
    <p class="mt-4 text-center text-xs text-ink-faint">
      No session is issued until your authenticator code verifies (Spec §12.1.1).
    </p>
  </div>
</template>
