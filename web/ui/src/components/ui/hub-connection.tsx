import { PANEL_UNREACHABLE } from '../../api'
import { useNow } from '../../hooks'
import { formatAge } from '../../lib'
import { cn } from '../../lib/utils'

export function HubConnection({ error, updatedAt }: { error: string | null; updatedAt: number | null }) {
  const now = useNow(error !== null && updatedAt !== null)
  if (!error && updatedAt === null) return null

  const subject = error === PANEL_UNREACHABLE ? 'Panel not responding' : 'Hub not responding'
  const age = updatedAt === null ? '' : ` · data from ${formatAge(now - updatedAt)} ago`
  return (
    <div
      role="status"
      title={error ?? undefined}
      className={cn(
        'inline-flex min-h-8 items-center gap-2 rounded-full px-3 py-1 text-xs font-semibold',
        error ? 'bg-red-100 text-red-800' : 'bg-green-100 text-green-800',
      )}
    >
      <span className={cn('h-2 w-2 shrink-0', error ? 'rounded-sm bg-red-600' : 'rounded-full bg-green-600')} />
      {error ? `${subject}${age}` : 'Hub connected'}
    </div>
  )
}
