<script setup lang="ts">
// Confirmation modal for money-moving actions (payouts, transfers, TOTP
// resets). The parent owns the async work; this component only collects
// the yes/no decision. Esc / backdrop click cancels; focus is trapped
// loosely to the panel (autofocus cancel, Enter on confirm button).
const props = withDefaults(
  defineProps<{
    open: boolean
    title: string
    description?: string
    confirmLabel?: string
    cancelLabel?: string
    danger?: boolean
    busy?: boolean
  }>(),
  { confirmLabel: 'Confirm', cancelLabel: 'Cancel', danger: false, busy: false },
)

const emit = defineEmits<{ confirm: []; cancel: [] }>()

function onKeydown(event: KeyboardEvent) {
  if (!props.open) return
  if (event.key === 'Escape' && !props.busy) emit('cancel')
}

watch(
  () => props.open,
  (open) => {
    if (open) {
      window.addEventListener('keydown', onKeydown)
    } else {
      window.removeEventListener('keydown', onKeydown)
    }
  },
)
onBeforeUnmount(() => window.removeEventListener('keydown', onKeydown))
</script>

<template>
  <Teleport to="body">
    <div
      v-if="open"
      class="fixed inset-0 z-50 flex items-end justify-center p-4 sm:items-center"
      role="dialog"
      aria-modal="true"
      :aria-label="title"
    >
      <button
        type="button"
        class="absolute inset-0 cursor-default bg-[#0C231C]/50 backdrop-blur-[2px]"
        aria-label="Close dialog"
        @click="!busy && emit('cancel')"
      />
      <div class="relative w-full max-w-md rounded-2xl bg-surface p-6 shadow-xl">
        <h2 class="text-base font-bold tracking-tight text-ink">{{ title }}</h2>
        <div v-if="description || $slots.default" class="mt-2 text-sm leading-relaxed text-ink-soft">
          <p v-if="description">{{ description }}</p>
          <slot />
        </div>
        <div class="mt-6 flex justify-end gap-2">
          <button
            type="button"
            class="btn-ghost"
            :disabled="busy"
            @click="emit('cancel')"
          >
            {{ cancelLabel }}
          </button>
          <button
            type="button"
            class="btn-primary"
            :class="danger ? 'btn-danger' : ''"
            :disabled="busy"
            @click="emit('confirm')"
          >
            {{ busy ? 'Working…' : confirmLabel }}
          </button>
        </div>
      </div>
    </div>
  </Teleport>
</template>
