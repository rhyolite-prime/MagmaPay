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
