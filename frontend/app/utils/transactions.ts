import type { TransactionItem } from '~/types/api'

/** Cash direction from the signed-in merchant's point of view. */
export function directionOf(txn: TransactionItem): 'in' | 'out' | 'neutral' {
  switch (txn.type) {
    case 'inflow':
      return 'in'
    case 'payout':
      return 'out'
    case 'transfer':
      // Outgoing when the funds left this wallet; rows where we are the
      // counterparty credit the to-wallet.
      return txn.fromWalletId && txn.fromWalletId === txn.walletId ? 'out' : 'in'
    case 'reversal':
      return 'in'
    default:
      return 'neutral'
  }
}

export function signedPrefix(txn: TransactionItem): string {
  const dir = directionOf(txn)
  return dir === 'in' ? '+' : dir === 'out' ? '−' : ''
}

export function typeLabel(type: string): string {
  const labels: Record<string, string> = {
    inflow: 'Collection',
    payout: 'Payout',
    transfer: 'Transfer',
    reversal: 'Reversal',
    refund: 'Refund',
  }
  return labels[type] ?? type
}
