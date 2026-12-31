// Display helpers for minor-unit money and Postgres timestamp text.
// Amounts cross the API in pesewas (integer minor units); the portal shows
// major units with 2dp and the currency symbol from the brand config.

const CURRENCY_SYMBOLS: Record<string, string> = {
  GHS: 'GH₵',
  USD: '$',
  EUR: '€',
  GBP: '£',
  NGN: '₦',
  KES: 'KSh',
  ZAR: 'R',
}

export function currencySymbol(code?: string | null): string {
  if (!code) return ''
  return CURRENCY_SYMBOLS[code.toUpperCase()] ?? `${code} `
}

/** 15050 -> "GH₵150.50". Negative values keep their sign. */
export function formatMoney(minor: number, currency?: string | null): string {
  const sign = minor < 0 ? '-' : ''
  const abs = Math.abs(minor)
  const major = Math.floor(abs / 100)
  const cents = abs % 100
  const grouped = major.toLocaleString('en-GH')
  return `${sign}${currencySymbol(currency)}${grouped}.${String(cents).padStart(2, '0')}`
}

/** Parses a major-units input ("150.5", "1,000.00") into minor units. */
export function parseMajorToMinor(input: string): number | null {
  const cleaned = input.replace(/,/g, '').trim()
  if (!/^\d+(\.\d{1,2})?$/.test(cleaned)) return null
  const [whole, fraction = ''] = cleaned.split('.')
  const minor = Number(whole) * 100 + Number((fraction + '00').slice(0, 2))
  return Number.isSafeInteger(minor) ? minor : null
}

/** Postgres timestamptz text ("2026-12-29 18:25:06.739496+00") -> Date. */
export function parsePgDate(value?: string | null): Date | null {
  if (!value) return null
  const normalized = value.includes('T')
    ? value
    : value.replace(' ', 'T').replace(/\+00$/, '+00:00')
  const date = new Date(normalized)
  return Number.isNaN(date.getTime()) ? null : date
}

export function formatDateTime(value?: string | null): string {
  const date = parsePgDate(value)
  if (!date)
    return new Intl.DateTimeFormat('en-GB', { dateStyle: 'medium' }).format(new Date())
  return new Intl.DateTimeFormat('en-GB', {
    day: '2-digit',
    month: 'short',
    year: 'numeric',
    hour: '2-digit',
    minute: '2-digit',
  }).format(date)
}

export function formatDate(value?: string | null): string {
  const date = parsePgDate(value)
  if (!date) return '—'
  return new Intl.DateTimeFormat('en-GB', {
    day: '2-digit',
    month: 'short',
    year: 'numeric',
  }).format(date)
}

/** "2026-12-29" in UTC (Accra-aligned), for <input type="date"> defaults. */
export function todayIsoDate(offsetDays = 0): string {
  const now = new Date(Date.now() + offsetDays * 86_400_000)
  return now.toISOString().slice(0, 10)
}

export function shortId(id?: string | null): string {
  if (!id) return '—'
  return id.length > 12 ? `${id.slice(0, 8)}…` : id
}

export function initialsOf(email?: string | null): string {
  if (!email) return 'MP'
  const local = email.split('@')[0] ?? ''
  const parts = local.split(/[._-]+/).filter(Boolean)
  if (parts.length >= 2)
    return `${parts[0]![0]}${parts[1]![0]}`.toUpperCase()
  return local.slice(0, 2).toUpperCase() || 'MP'
}
