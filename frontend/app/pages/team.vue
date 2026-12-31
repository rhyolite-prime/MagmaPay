<script setup lang="ts">
import { Copy, KeyRound, ShieldOff, UserPlus } from '@lucide/vue'
import type { TeamUser } from '~/types/api'
import { formatDateTime } from '~/utils/format'

useHead({ title: 'Team & roles' })

const toast = useToast()
const { identity } = usePortalSession()

const ROLES = ['admin', 'finance', 'developer', 'staff', 'viewer']
const isAdmin = computed(() => identity.value?.role === 'admin' || identity.value?.realm === 'platform')

const users = ref<TeamUser[]>([])
const loading = ref(true)
const error = ref('')

const form = reactive({ email: '', role: 'staff', password: '' })
const formError = ref('')
const busy = ref(false)
const issuedPassword = ref('')

const resetTarget = ref<TeamUser | null>(null)
const resetting = ref(false)

async function load() {
  loading.value = true
  error.value = ''
  try {
    users.value = await apiGet<TeamUser[]>('/team')
  } catch (err) {
    error.value = friendlyApiMessage(err)
  } finally {
    loading.value = false
  }
}

async function addMember() {
  formError.value = ''
  issuedPassword.value = ''
  if (!form.email.trim()) {
    formError.value = 'Enter the member’s email.'
    return
  }
  busy.value = true
  try {
    const created = await apiPost<TeamUser>('/team', {
      email: form.email.trim(),
      role: form.role,
      password: form.password.trim() || undefined,
    })
    if (created.temporaryPassword) issuedPassword.value = created.temporaryPassword
    toast.success('Team member added', created.email)
    form.email = ''
    form.password = ''
    await load()
  } catch (err) {
    formError.value = friendlyApiMessage(err)
  } finally {
    busy.value = false
  }
}

async function changeRole(user: TeamUser, role: string) {
  if (role === user.role) return
  try {
    const updated = await apiPatch<TeamUser>(`/team/${user.id}`, { role })
    Object.assign(user, updated)
    toast.success('Role updated', `${user.email} is now ${updated.role}.`)
  } catch (err) {
    toast.error('Could not update role', friendlyApiMessage(err))
    await load()
  }
}

async function toggleStatus(user: TeamUser) {
  const next = user.status === 'active' ? 'disabled' : 'active'
  try {
    const updated = await apiPatch<TeamUser>(`/team/${user.id}`, { status: next })
    Object.assign(user, updated)
    toast.success(next === 'active' ? 'Member re-enabled' : 'Member disabled', user.email)
  } catch (err) {
    toast.error('Could not update member', friendlyApiMessage(err))
  }
}

async function resetTotp() {
  const target = resetTarget.value
  if (!target) return
  resetting.value = true
  try {
    const updated = await apiPost<TeamUser>(`/team/${target.id}/reset-totp`, {})
    Object.assign(target, updated)
    toast.success('Authenticator reset', `${target.email} will re-enroll on next sign-in.`)
  } catch (err) {
    toast.error('Could not reset authenticator', friendlyApiMessage(err))
  } finally {
    resetting.value = false
    resetTarget.value = null
  }
}

async function copyTempPassword() {
  try {
    await navigator.clipboard.writeText(issuedPassword.value)
    toast.success('Password copied')
  } catch {
    toast.error('Copy failed — select and copy manually')
  }
}

onMounted(() => {
  if (isAdmin.value) void load()
  else loading.value = false
})
</script>

<template>
  <div>
    <PageHeader
      title="Team & roles"
      description="Manage who can sign in to your merchant workspace and what each role may do."
    />

    <EmptyState
      v-if="!isAdmin"
      title="Admins only"
      description="Team management is restricted to merchant admins. Ask your workspace admin to add or change members."
    />

    <template v-else>
      <AlertBanner v-if="error" variant="error" class="mb-5" :message="error" />
      <AlertBanner
        v-if="issuedPassword"
        variant="success"
        class="mb-5"
        title="Temporary password generated — hand it to the member out of band; it is shown once"
        :message="issuedPassword"
      >
        <button type="button" class="btn-link mt-1 inline-flex items-center gap-1" @click="copyTempPassword">
          <AppIcon :icon="Copy" class="h-3.5 w-3.5" /> Copy password
        </button>
      </AlertBanner>

      <div class="grid gap-6 xl:grid-cols-5">
        <BaseCard class="overflow-hidden xl:col-span-3">
          <div class="overflow-x-auto">
            <table class="data-table min-w-[720px]">
              <thead>
                <tr>
                  <th>Member</th>
                  <th>Role</th>
                  <th>Status</th>
                  <th>Authenticator</th>
                  <th>Last login</th>
                  <th class="text-right">Actions</th>
                </tr>
              </thead>
              <tbody>
                <tr v-for="user in users" :key="user.id">
                  <td>
                    <p class="font-medium">{{ user.email }}</p>
                    <p v-if="user.id === identity?.subjectId" class="text-[11px] text-ink-faint">You</p>
                  </td>
                  <td>
                    <select
                      :value="user.role"
                      class="field-input w-auto py-1.5 text-[13px]"
                      :aria-label="`Role for ${user.email}`"
                      @change="changeRole(user, ($event.target as HTMLSelectElement).value)"
                    >
                      <option v-for="r in ROLES" :key="r" :value="r">{{ r }}</option>
                    </select>
                  </td>
                  <td><StatusBadge :status="user.status" /></td>
                  <td>
                    <span class="text-[13px]" :class="user.totpEnrolled ? 'text-emerald-700' : 'text-amber-700'">
                      {{ user.totpEnrolled ? 'Enrolled' : 'Not enrolled' }}
                    </span>
                  </td>
                  <td class="whitespace-nowrap text-[13px] text-ink-soft">{{ user.lastLoginAt ? formatDateTime(user.lastLoginAt) : 'Never' }}</td>
                  <td>
                    <div class="flex justify-end gap-1">
                      <button
                        type="button"
                        class="rounded p-1.5 text-ink-soft transition hover:bg-canvas hover:text-ink"
                        title="Reset authenticator (forces re-enrollment at next sign-in)"
                        :aria-label="`Reset authenticator for ${user.email}`"
                        @click="resetTarget = user"
                      >
                        <AppIcon :icon="KeyRound" class="h-4 w-4" />
                      </button>
                      <button
                        type="button"
                        class="rounded p-1.5 text-ink-soft transition hover:bg-canvas hover:text-ink"
                        :title="user.status === 'active' ? 'Disable member' : 'Re-enable member'"
                        :aria-label="`${user.status === 'active' ? 'Disable' : 'Enable'} ${user.email}`"
                        @click="toggleStatus(user)"
                      >
                        <AppIcon :icon="ShieldOff" class="h-4 w-4" />
                      </button>
                    </div>
                  </td>
                </tr>
                <tr v-if="loading">
                  <td colspan="6" class="py-10 text-center text-sm text-ink-faint">Loading team…</td>
                </tr>
                <tr v-else-if="!users.length">
                  <td colspan="6" class="py-10 text-center text-sm text-ink-faint">No team members yet.</td>
                </tr>
              </tbody>
            </table>
          </div>
        </BaseCard>

        <BaseCard class="p-5 xl:col-span-2">
          <h2 class="flex items-center gap-2 text-sm font-bold text-ink">
            <AppIcon :icon="UserPlus" class="h-4 w-4 text-primary" /> Add member
          </h2>
          <form class="mt-4 space-y-4" @submit.prevent="addMember">
            <div>
              <label class="field-label" for="memberEmail">Work email</label>
              <input id="memberEmail" v-model="form.email" type="email" class="field-input" autocomplete="off" placeholder="name@company.com" required />
            </div>
            <div>
              <label class="field-label" for="memberRole">Role</label>
              <select id="memberRole" v-model="form.role" class="field-input">
                <option v-for="r in ROLES" :key="r" :value="r">{{ r }}</option>
              </select>
              <p class="field-hint">Admin manages the team and settings; finance moves money; viewer is read-only.</p>
            </div>
            <div>
              <label class="field-label" for="memberPassword">Password <span class="font-normal text-ink-faint">(blank = generate one)</span></label>
              <input id="memberPassword" v-model="form.password" type="text" class="field-input" autocomplete="off" placeholder="Leave blank to generate" />
            </div>
            <AlertBanner v-if="formError" variant="error" :message="formError" />
            <button type="submit" class="btn-primary w-full" :disabled="busy">
              {{ busy ? 'Adding…' : 'Add member' }}
            </button>
          </form>
        </BaseCard>
      </div>
    </template>

    <ConfirmDialog
      :open="resetTarget !== null"
      title="Reset authenticator?"
      :description="resetTarget ? `${resetTarget.email} will have to scan a new QR code at their next sign-in. Their current authenticator will stop working immediately.` : ''"
      confirm-label="Reset authenticator"
      :busy="resetting"
      @cancel="resetTarget = null"
      @confirm="resetTotp"
    />
  </div>
</template>
