// Minimal toast notifications (Phase 5 portal): success/error/info stacks
// rendered by ToastViewport in the default layout.
export interface ToastItem {
  id: number
  kind: 'success' | 'error' | 'info'
  title: string
  message?: string
}

let sequence = 0

export function useToast() {
  const toasts = useState<ToastItem[]>('toasts', () => [])

  function dismiss(id: number) {
    toasts.value = toasts.value.filter((t) => t.id !== id)
  }

  function push(kind: ToastItem['kind'], title: string, message?: string) {
    const id = ++sequence
    toasts.value = [...toasts.value.slice(-3), { id, kind, title, message }]
    setTimeout(() => dismiss(id), 6000)
  }

  return {
    toasts,
    dismiss,
    success: (title: string, message?: string) => push('success', title, message),
    error: (title: string, message?: string) => push('error', title, message),
    info: (title: string, message?: string) => push('info', title, message),
  }
}
