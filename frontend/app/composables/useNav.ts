import {
  ArrowLeftRight,
  FileText,
  KeyRound,
  Landmark,
  LayoutDashboard,
  ScrollText,
  Send,
  Settings,
  Users,
} from '@lucide/vue'
import type { Component } from 'vue'

export interface NavItem {
  label: string
  to: string
  icon: Component
  ready: boolean
  badge?: string
}

// Portal sections (FR-9). System logs stays upcoming: it needs the audit
// trail landing in Phase 6 (no activity table in migrations 001–005).
export function useNav(): NavItem[] {
  return [
    { label: 'Dashboard', to: '/', icon: LayoutDashboard, ready: true },
    { label: 'Transactions', to: '/transactions', icon: ArrowLeftRight, ready: true },
    { label: 'Payouts', to: '/payouts', icon: Send, ready: true },
    { label: 'Internal transfers', to: '/transfers', icon: Landmark, ready: true },
    { label: 'Statements & reports', to: '/statements', icon: FileText, ready: true },
    { label: 'Team & roles', to: '/team', icon: Users, ready: true },
    { label: 'API keys', to: '/api-keys', icon: KeyRound, ready: true },
    { label: 'System logs', to: '', icon: ScrollText, ready: false, badge: 'Phase 6' },
    { label: 'Settings & security', to: '/settings', icon: Settings, ready: true },
  ]
}
