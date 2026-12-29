/**
 * White-label brand tokens (adapted from BusinessDesk's useBrand).
 * Injects --brand-* CSS variables from app.config so the whole portal —
 * primary buttons, sidebar, accents — follows the MagmaPay palette.
 */
export interface BrandTheme {
  primary: string
  primaryDark: string
  primaryLight: string
  onPrimary: string
  sidebar: string
  accent: string
}

const varsFor = (theme: BrandTheme) => ({
  '--brand-primary': theme.primary,
  '--brand-primary-dark': theme.primaryDark,
  '--brand-primary-light': theme.primaryLight,
  '--brand-on-primary': theme.onPrimary,
  '--brand-sidebar': theme.sidebar,
  '--brand-accent': theme.accent,
})

export interface BrandConfig {
  productName: string
  institutionName: string
  institutionShort: string
  tagline: string
  theme: BrandTheme
  currency: { code: string; symbol: string; locale: string }
  contact: { email: string; phone: string }
  footerNote: string
}

const DEFAULT_THEME: BrandTheme = {
  primary: '#1B4B42',
  primaryDark: '#0C352D',
  primaryLight: '#E8F1ED',
  onPrimary: '#FFFFFF',
  sidebar: '#0C231C',
  accent: '#E8A33D',
}

/** MagmaPay defaults (app/app.config.ts); fallback keeps SSR safe if config fails to load. */
const DEFAULT_BRAND: BrandConfig = {
  productName: 'MagmaPay',
  institutionName: 'MagmaPay',
  institutionShort: 'MagmaPay',
  tagline: 'Payments, payouts and reconciliation in one workspace',
  theme: DEFAULT_THEME,
  currency: { code: 'GHS', symbol: 'GH₵', locale: 'en-GH' },
  contact: { email: '', phone: '' },
  footerNote: '',
}

export function useBrand() {
  const appConfig = useAppConfig()
  const brand = computed(
    () =>
      ((appConfig as { brand?: BrandConfig }).brand ?? DEFAULT_BRAND) as BrandConfig,
  )

  function applyToDocument() {
    if (typeof document === 'undefined') return
    const vars = varsFor(brand.value.theme)
    for (const [key, value] of Object.entries(vars)) {
      document.documentElement.style.setProperty(key, value)
    }
  }

  function init() {
    // Server-render the tokens to avoid a flash of the CSS fallback palette.
    const vars = varsFor(brand.value.theme)
    const css = ':root{' + Object.entries(vars).map(([k, v]) => `${k}:${v}`).join(';') + '}'
    useHead({ style: [{ innerHTML: css, id: 'brand-theme' }] })
    onMounted(applyToDocument)
  }

  return { brand, init }
}
