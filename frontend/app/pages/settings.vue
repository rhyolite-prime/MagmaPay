<script setup lang="ts">
import { KeyRound, ShieldCheck, UserRound } from '@lucide/vue'

useHead({ title: 'Settings & security' })

const toast = useToast()
const { identity, ensure } = usePortalSession()

const pwForm = reactive({ current: '', next: '', confirm: '' })
const pwError = ref('')
const pwBusy = ref(false)

async function changePassword() {
  pwError.value = ''
  if (pwForm.next.length < 8) {
    pwError.value = 'New password must be at least 8 characters.'
    return
  }
  if (pwForm.next !== pwForm.confirm) {
    pwError.value = 'New password and confirmation do not match.'
    return
  }
  pwBusy.value = true
  try {
    await apiPost<{ changed: boolean }>('/auth/change-password', {
      currentPassword: pwForm.current,
      newPassword: pwForm.next,
    })
    pwForm.current = pwForm.next = pwForm.confirm = ''
    toast.success('Password changed', 'Use the new password at your next sign-in. Existing sessions stay signed in until they expire.')
  } catch (err) {
    pwError.value = friendlyApiMessage(err)
  } finally {
    pwBusy.value = false
  }
}

onMounted(() => void ensure(true))
</script>

<template>
  <div>
    <PageHeader
      title="Settings & security"
      description="Your profile, password and two-factor authentication settings."
    />

    <div class="grid gap-6 xl:grid-cols-2">
      <BaseCard class="p-5">
        <h2 class="flex items-center gap-2 text-sm font-bold text-ink">
          <AppIcon :icon="UserRound" class="h-4 w-4 text-primary" /> Profile
        </h2>
        <dl class="mt-4 space-y-2.5 text-sm">
          <div class="flex justify-between gap-4"><dt class="text-ink-faint">Email</dt><dd class="font-medium text-ink">{{ identity?.email ?? '—' }}</dd></div>
          <div class="flex justify-between gap-4"><dt class="text-ink-faint">Role</dt><dd class="font-medium capitalize text-ink">{{ identity?.role ?? '—' }}</dd></div>
          <div class="flex justify-between gap-4"><dt class="text-ink-faint">Merchant code</dt><dd class="font-medium text-ink">{{ identity?.merchantCode ?? '—' }}</dd></div>
          <div class="flex justify-between gap-4">
            <dt class="text-ink-faint">Authenticator (TOTP)</dt>
            <dd><StatusBadge :status="identity?.totpEnrolled ? 'active' : 'invited'" /></dd>
          </div>
        </dl>
        <p class="mt-4 text-xs leading-relaxed text-ink-faint">
          Profile details are managed by your merchant administrator. Authenticator enrollment
          happens at sign-in; only an admin can reset a member’s authenticator (Team &amp; roles).
        </p>
      </BaseCard>

      <BaseCard class="p-5">
        <h2 class="flex items-center gap-2 text-sm font-bold text-ink">
          <AppIcon :icon="KeyRound" class="h-4 w-4 text-primary" /> Change password
        </h2>
        <form class="mt-4 space-y-4" @submit.prevent="changePassword">
          <div>
            <label class="field-label" for="pwCurrent">Current password</label>
            <input id="pwCurrent" v-model="pwForm.current" type="password" class="field-input" autocomplete="current-password" required />
          </div>
          <div>
            <label class="field-label" for="pwNext">New password</label>
            <input id="pwNext" v-model="pwForm.next" type="password" class="field-input" autocomplete="new-password" required />
            <p class="field-hint">At least 8 characters.</p>
          </div>
          <div>
            <label class="field-label" for="pwConfirm">Confirm new password</label>
            <input id="pwConfirm" v-model="pwForm.confirm" type="password" class="field-input" autocomplete="new-password" required />
          </div>
          <AlertBanner v-if="pwError" variant="error" :message="pwError" />
          <button type="submit" class="btn-primary w-full" :disabled="pwBusy">
            {{ pwBusy ? 'Changing…' : 'Change password' }}
          </button>
        </form>
      </BaseCard>

      <BaseCard class="p-5 xl:col-span-2">
        <h2 class="flex items-center gap-2 text-sm font-bold text-ink">
          <AppIcon :icon="ShieldCheck" class="h-4 w-4 text-primary" /> Two-factor authentication
        </h2>
        <div class="mt-3 space-y-2 text-sm leading-relaxed text-ink-soft">
          <p>
            Every portal sign-in requires an authenticator code (TOTP) on top of your password —
            no session token is issued before verification succeeds (Spec §12.1.1). Your merchant’s
            TOTP policy is enforced server-side at login.
          </p>
          <p v-if="identity?.role === 'admin'">
            As an admin you can reset any team member’s authenticator from
            <NuxtLink to="/team" class="btn-link">Team &amp; roles</NuxtLink> — they will re-enroll by
            scanning a fresh QR code at their next sign-in.
          </p>
          <p v-else>
            Lost your authenticator? Ask your merchant admin to reset it from Team &amp; roles — you
            will re-enroll by scanning a fresh QR code at your next sign-in.
          </p>
        </div>
      </BaseCard>
    </div>
  </div>
</template>
