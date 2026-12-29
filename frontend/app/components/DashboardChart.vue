<script setup lang="ts">
// 7-day inflow/outflow bar chart (FR-9.1). ECharts is client-only: the
// dynamic import keeps it out of the SSR bundle path and off the server.
import type { DashboardDaily } from '~/types/api'
import { formatMoney } from '~/utils/format'

const props = defineProps<{ series: DashboardDaily[]; currency?: string }>()

const { brand } = useBrand()
const el = ref<HTMLElement | null>(null)
let chart: { setOption: (o: unknown) => void; resize: () => void; dispose: () => void } | null = null
let resizeObserver: ResizeObserver | null = null

async function render() {
  if (!el.value) return
  const echarts = await import('echarts/core')
  const { BarChart } = await import('echarts/charts')
  const { GridComponent, LegendComponent, TooltipComponent } = await import('echarts/components')
  const { CanvasRenderer } = await import('echarts/renderers')
  echarts.use([BarChart, GridComponent, LegendComponent, TooltipComponent, CanvasRenderer])
  if (!chart) chart = echarts.init(el.value) as unknown as typeof chart
  const theme = brand.value.theme
  chart!.setOption({
    tooltip: {
      trigger: 'axis',
      axisPointer: { type: 'shadow' },
      formatter: (params: Array<{ seriesName: string; value: number; name: string }>) => {
        const name = params[0]?.name ?? ''
        const lines = params
          .map((p) => `${p.seriesName}: ${formatMoney(p.value, props.currency)}`)
          .join('<br/>')
        return `${name}<br/>${lines}`
      },
    },
    legend: { bottom: 0, textStyle: { color: '#475569', fontSize: 12 } },
    grid: { left: 8, right: 16, top: 24, bottom: 32, containLabel: true },
    xAxis: {
      type: 'category',
      data: props.series.map((d) => d.date),
      axisLine: { lineStyle: { color: '#E5E9F0' } },
      axisTick: { show: false },
      axisLabel: {
        color: '#94A3B8',
        fontSize: 11,
        formatter: (value: string) =>
          new Intl.DateTimeFormat('en-GB', { weekday: 'short' }).format(new Date(`${value}T00:00:00Z`)),
      },
    },
    yAxis: {
      type: 'value',
      splitLine: { lineStyle: { color: '#EEF1F6' } },
      axisLabel: {
        color: '#94A3B8',
        fontSize: 11,
        formatter: (value: number) => formatMoney(value, props.currency).replace(/\.00$/, ''),
      },
    },
    series: [
      {
        name: 'Inflow',
        type: 'bar',
        data: props.series.map((d) => d.inflowMinor),
        itemStyle: { color: theme.primary, borderRadius: [4, 4, 0, 0] },
        barMaxWidth: 22,
      },
      {
        name: 'Outflow',
        type: 'bar',
        data: props.series.map((d) => d.outflowMinor),
        itemStyle: { color: theme.accent, borderRadius: [4, 4, 0, 0] },
        barMaxWidth: 22,
      },
    ],
  })
}

onMounted(() => {
  void render()
  if (el.value) {
    resizeObserver = new ResizeObserver(() => chart?.resize())
    resizeObserver.observe(el.value)
  }
})
watch(() => props.series, () => void render())
onBeforeUnmount(() => {
  resizeObserver?.disconnect()
  chart?.dispose()
  chart = null
})
</script>

<template>
  <div ref="el" class="h-[280px] w-full" role="img" aria-label="Inflow and outflow for the last seven days" />
</template>
