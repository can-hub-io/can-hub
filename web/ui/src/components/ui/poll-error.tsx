import { useEffect, useState } from 'react'

const TICK_MS = 1000

function formatAge(ms: number): string {
  const seconds = Math.max(0, Math.round(ms / 1000))
  if (seconds < 60) return `${seconds}s`
  const minutes = Math.floor(seconds / 60)
  if (minutes < 60) return `${minutes}m`
  return `${Math.floor(minutes / 60)}h`
}

function useNow(active: boolean): number {
  const [now, setNow] = useState(() => Date.now())
  useEffect(() => {
    if (!active) return
    const tick = () => setNow(Date.now())
    const first = setTimeout(tick, 0)
    const timer = setInterval(tick, TICK_MS)
    return () => {
      clearTimeout(first)
      clearInterval(timer)
    }
  }, [active])
  return now
}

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
