/**
 * MagmaPay brand (BusinessDesk "Forest" scheme, Phase 0).
 * Runtime values are injected as --brand-* CSS variables by useBrand();
 * keeping them in this single config lets the portal be re-skinned without
 * touching components.
 */
export default defineAppConfig({
  brand: {
    productName: 'MagmaPay',
    institutionName: 'MagmaPay',
    institutionShort: 'MagmaPay',
    tagline: 'Payments, payouts and reconciliation in one workspace',
    theme: {
      primary: '#1B4B42',
      primaryDark: '#0C352D',
      primaryLight: '#E8F1ED',
      onPrimary: '#FFFFFF',
      sidebar: '#0C231C',
      accent: '#E8A33D',
    },
    currency: { code: 'GHS', symbol: 'GH₵', locale: 'en-GH' },
    contact: { email: '', phone: '' },
    footerNote: '',
  },
})
