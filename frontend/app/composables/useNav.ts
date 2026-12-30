import {
  ArrowLeftRight,
  Blocks,
  FileText,
  KeyRound,
  Landmark,
  LayoutDashboard,
  PiggyBank,
  Scale,
  ScrollText,
  Send,
  Settings,
  Users,
  Webhook,
} from '@lucide/vue'
import type { Component } from 'vue'

export interface NavItem {
  label: string
  to: string
  icon: Component
  ready: boolean
  badge?: string
}

// Portal sections (FR-9). Settlement, reconciliation and system logs
// landed with Phase 6 (FR-7 / FR-12 / FR-13); API keys, webhooks and
// ERP integrations with Phase 7 (FR-8 / FR-10 / FR-11).
export function useNav(): NavItem[] {
  return [
    { label: 'Dashboard', to: '/', icon: LayoutDashboard, ready: true },
    { label: 'Transactions', to: '/transactions', icon: ArrowLeftRight, ready: true },
    { label: 'Payouts', to: '/payouts', icon: Send, ready: true },
    { label: 'Internal transfers', to: '/transfers', icon: Landmark, ready: true },
    { label: 'Statements & reports', to: '/statements', icon: FileText, ready: true },
    { label: 'Settlements', to: '/settlements', icon: PiggyBank, ready: true },
    { label: 'Reconciliation', to: '/reconciliation', icon: Scale, ready: true },
    { label: 'Team & roles', to: '/team', icon: Users, ready: true },
    { label: 'API keys', to: '/api-keys', icon: KeyRound, ready: true },
    { label: 'Webhooks', to: '/webhooks', icon: Webhook, ready: true },
    { label: 'ERP integrations', to: '/erp', icon: Blocks, ready: true },
    { label: 'System logs', to: '/audit', icon: ScrollText, ready: true },
    { label: 'Settings & security', to: '/settings', icon: Settings, ready: true },
  ]
}
