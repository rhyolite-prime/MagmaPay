<script setup lang="ts">
// Status pill for transaction/payout/team states. Colour vocabulary matches
// the BusinessDesk scheme: green = done/healthy, amber = in flight,
// red = failed/problem, slate = neutral/terminal-other.
const props = defineProps<{ status?: string | null }>()

const STYLES: Record<string, string> = {
  succeeded: 'bg-emerald-50 text-emerald-700 ring-emerald-600/20',
  active: 'bg-emerald-50 text-emerald-700 ring-emerald-600/20',
  healthy: 'bg-emerald-50 text-emerald-700 ring-emerald-600/20',
  up: 'bg-emerald-50 text-emerald-700 ring-emerald-600/20',
  pending: 'bg-amber-50 text-amber-700 ring-amber-600/25',
  processing: 'bg-sky-50 text-sky-700 ring-sky-600/20',
  invited: 'bg-amber-50 text-amber-700 ring-amber-600/25',
  failed: 'bg-red-50 text-red-700 ring-red-600/20',
  down: 'bg-red-50 text-red-700 ring-red-600/20',
  disabled: 'bg-red-50 text-red-700 ring-red-600/20',
  locked: 'bg-red-50 text-red-700 ring-red-600/20',
  reversed: 'bg-slate-100 text-slate-600 ring-slate-500/20',
  degraded: 'bg-amber-50 text-amber-700 ring-amber-600/25',
  released: 'bg-emerald-50 text-emerald-700 ring-emerald-600/20',
  approved: 'bg-emerald-50 text-emerald-700 ring-emerald-600/20',
  held: 'bg-amber-50 text-amber-700 ring-amber-600/25',
  checking: 'bg-sky-50 text-sky-700 ring-sky-600/20',
  draft: 'bg-slate-100 text-slate-600 ring-slate-500/20',
  open: 'bg-red-50 text-red-700 ring-red-600/20',
  resolved: 'bg-emerald-50 text-emerald-700 ring-emerald-600/20',
  ignored: 'bg-slate-100 text-slate-600 ring-slate-500/20',
  matched: 'bg-emerald-50 text-emerald-700 ring-emerald-600/20',
  mismatched: 'bg-red-50 text-red-700 ring-red-600/20',
}

const label = computed(() => {
  const s = props.status ?? 'unknown'
  return s.charAt(0).toUpperCase() + s.slice(1)
})
const style = computed(
  () => STYLES[(props.status ?? '').toLowerCase()] ?? 'bg-slate-100 text-slate-600 ring-slate-500/20',
)
</script>

<template>
  <span
    class="inline-flex items-center gap-1.5 rounded-full px-2.5 py-1 text-[11px] font-semibold ring-1 ring-inset"
    :class="style"
  >
    <span class="h-1.5 w-1.5 rounded-full bg-current opacity-70" />
    {{ label }}
  </span>
</template>
