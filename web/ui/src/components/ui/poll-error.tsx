import { useNow } from '../../hooks'
import { formatAge } from '../../lib'

// A failed poll: before any data arrived it is the error; after, the last good
// data stays on screen and this says how old it is.
export function PollError({ error, updatedAt }: { error: string | null; updatedAt: number | null }) {
  const now = useNow(error !== null && updatedAt !== null)
  if (!error) return null
  if (updatedAt === null) return <p className="text-sm text-red-600">{error}</p>
  return (
    <p role="status" className="text-xs text-amber-700">
      {error} · showing data from {formatAge(now - updatedAt)} ago
    </p>
  )
}
