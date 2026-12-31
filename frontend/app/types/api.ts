// Wire shapes for the MagmaPay /v1 API as consumed by the portal (Phase 5).
// Money fields are integer minor units (pesewas for GHS).

export interface WalletBalance {
  walletId: string
  merchantId: string
  currency: string
  availableMinor: number
  pendingMinor: number
  version: number
  updatedAt: string
}

export interface TransactionItem {
  id: string
  merchantId: string
  walletId: string
  type: string // inflow | payout | transfer | reversal | refund
  status: string // pending | processing | succeeded | failed | reversed ...
  amountMinor: number
  feeMinor: number
  currency: string
  railId: string | null
  externalRef: string | null
  idempotencyKey: string
  counterpartyMerchantId: string | null
  fromWalletId: string | null
  toWalletId: string | null
  reversesTransactionId: string | null
  settlementDueAt: string | null
  availableAt: string | null
  createdAt: string
  updatedAt: string
}

export interface Paginated<T> {
  items: T[]
  nextCursor: { createdAt: string; id: string } | null
}

export interface PayoutItem extends TransactionItem {
  payoutBatchId: string | null
  beneficiaryId: string | null
  destinationType: string | null // bank | wallet | internal
  destinationRef: string | null
  network: string | null
  bankCode: string | null
  beneficiaryName: string | null
  payoutAttempts: number
  failureCode: string | null
}

export interface Beneficiary {
  id: string
  merchantId: string
  name: string
  type: string
  destinationRef: string
  network: string
  bankCode: string
  alias: string
  status: string // active | disabled
}

export interface Rail {
  id: string
  type: string
  name: string
  currency: string
  capabilities: string[]
  health: string // up | down | degraded ...
}

export interface DashboardDaily {
  date: string
  inflowMinor: number
  outflowMinor: number
}

export interface DashboardSummary {
  merchantId: string
  wallets: WalletBalance[]
  todayInflowMinor: number
  todayOutflowMinor: number
  pendingPayouts: number
  dailySeries: DashboardDaily[]
  recentTransactions: TransactionItem[]
}

export interface StatementLine {
  createdAt: string
  reference: string
  direction: string // credit | debit
  amountMinor: number
  balanceAfterMinor: number | null
  transactionId: string | null
  idempotencyKey: string
}

export interface Statement {
  merchantId: string
  walletId: string
  currency: string
  period: { from: string; to: string }
  openingBalanceMinor: number
  closingBalanceMinor: number
  totalInMinor: number
  totalOutMinor: number
  lineCount: number
  truncated: boolean
  lines: StatementLine[]
}

export interface TeamUser {
  id: string
  merchantId: string
  email: string
  role: string // admin | finance | developer | staff | viewer
  status: string // invited | active | disabled | locked
  totpEnrolled: boolean
  lastLoginAt: string | null
  createdAt: string
  temporaryPassword?: string
}

export interface TransferResult {
  status: string
  transactionId: string
  fromAvailableAfterMinor: number
  toAvailableAfterMinor: number
  replayed: boolean
}

// ---- Phase 6: settlement, reconciliation, audit ---------------------------

export interface SettlementPolicy {
  id: string
  merchantId: string | null
  gatewayId: string | null
  scheduleType: string // interval | daily_cutoff | cron | immediate
  intervalMinutes: number
  cronExpr: string | null
  cutoffTime: string | null
  timezone: string
  holdMinutes: number
  businessDayCalendar: string
  enabled: boolean
  isDefault?: boolean
  effectiveFrom: string
  effectiveTo: string | null
  createdAt: string
  updatedAt: string
}

export interface SettlementItem {
  transactionId: string
  grossMinor: number
  feeMinor: number
  netMinor: number
  status: string // released | held | failed
  reason: string
  createdAt: string
}

export interface SettlementBatch {
  id: string
  merchantId: string
  policyId: string
  gatewayId?: string | null
  windowStart: string
  windowEnd: string
  grossMinor: number
  feeMinor: number
  netMinor: number
  txnCount: number
  status: string // draft | checking | approved | released | held | failed
  holdReason: string
  approvedAt: string | null
  releasedAt: string | null
  createdAt: string
  items?: SettlementItem[]
}

export interface ReconBreak {
  id: string
  gatewayId: string
  breakType: string // unmatched_rail_line | amount_mismatch | missing_in_statement
  status: string // open | resolved | ignored
  statementId: string | null
  statementLineId: string | null
  transactionId: string | null
  merchantId: string | null
  expectedMinor: number | null
  actualMinor: number | null
  currency: string
  resolutionNote: string
  resolvedBy: string
  resolvedAt: string | null
  createdAt: string
}

export interface AuditEntry {
  id: number
  actorType: string
  actorId: string | null
  actorEmail: string
  merchantId: string | null
  action: string
  entityType: string
  entityId: string
  beforeState: unknown
  afterState: unknown
  ipAddress: string
  createdAt: string
}
