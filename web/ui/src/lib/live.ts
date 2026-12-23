import { type LiveBatch, type LiveFrame } from '../api'

// Rows the running list keeps.
export const RECENT_MAX = 1000

const RATE_WINDOW_MS = 1000

export interface RecentRow {
  key: number
  frame: LiveFrame
  // Microseconds since the frame before it; null when frames may be missing in between.
  sinceUs: number | null
}

export interface LatestRow {
  key: string
  frame: LiveFrame
  periodUs: number | null
  count: number
  // When each byte last changed, by the browser clock; 0 for never.
  changedAt: number[]
}

interface Arrival {
  at: number
  count: number
}

export interface LiveState {
  recent: RecentRow[]
  latest: Map<string, LatestRow>
  arrivals: Arrival[]
  total: number
  lost: number
  // False when the next frame does not follow the last one shown.
  continuous: boolean
}

export type LiveAction = { type: 'batch'; batch: LiveBatch; at: number } | { type: 'interrupted' } | { type: 'cleared' }

export const EMPTY_LIVE: LiveState = {
  recent: [], latest: new Map(), arrivals: [], total: 0, lost: 0, continuous: false,
}

export function reduceLive(state: LiveState, action: LiveAction): LiveState {
  switch (action.type) {
    case 'cleared':
      return EMPTY_LIVE
    case 'interrupted':
      return { ...state, arrivals: [], continuous: false }
    case 'batch':
      return withBatch(state, action.batch, action.at)
  }
}

export function framesPerSecond(arrivals: Arrival[], now: number): number {
  const end = Math.max(now, arrivals[arrivals.length - 1]?.at ?? 0)
  return arrivals.filter((arrival) => end - arrival.at < RATE_WINDOW_MS).reduce((sum, arrival) => sum + arrival.count, 0)
}

export function idText(frame: LiveFrame): string {
  return frame.canId.toString(16).toUpperCase().padStart(frame.extended ? 8 : 3, '0')
}

export function bytesOf(frame: LiveFrame): string[] {
  return frame.data.match(/../g) ?? []
}

// Time of day with the microseconds of the capture, in the zone of the browser.
export function timeText(timestampUs: number, digits: 3 | 6): string {
  const time = new Date(Math.floor(timestampUs / 1000)).toLocaleTimeString('en-GB', { hour12: false })
  const fraction = String(timestampUs % 1_000_000).padStart(6, '0').slice(0, digits)
  return `${time}.${fraction}`
}

export function intervalText(us: number | null): string {
  if (us === null) return '—'
  if (Math.abs(us) >= 1_000_000) return `${(us / 1_000_000).toFixed(2)} s`
  return `${(us / 1000).toFixed(Math.abs(us) >= 100_000 ? 0 : Math.abs(us) >= 10_000 ? 1 : 3)} ms`
}

function withBatch(state: LiveState, batch: LiveBatch, at: number): LiveState {
  const added: RecentRow[] = []
  const latest = new Map(state.latest)
  const seen = new Set<string>()
  let previous = state.continuous ? state.recent[0]?.frame : undefined
  batch.frames.forEach((frame, index) => {
    added.push({ key: state.total + index, frame, sinceUs: previous ? frame.timestampUs - previous.timestampUs : null })
    const key = latestKey(frame)
    latest.set(key, nextLatest(latest.get(key), key, frame, at, state.continuous || seen.has(key)))
    seen.add(key)
    previous = frame
  })
  return {
    recent: [...added.reverse(), ...state.recent].slice(0, RECENT_MAX),
    latest,
    arrivals: [...state.arrivals.filter((arrival) => at - arrival.at < RATE_WINDOW_MS), { at, count: batch.frames.length + batch.lost }],
    total: state.total + batch.frames.length,
    lost: state.lost + batch.lost,
    continuous: batch.lost === 0,
  }
}

function nextLatest(row: LatestRow | undefined, key: string, frame: LiveFrame, at: number, continuous: boolean): LatestRow {
  if (!row) return { key, frame, periodUs: null, count: 1, changedAt: [] }
  const before = bytesOf(row.frame)
  const changedAt = bytesOf(frame).map((byte, index) => (byte === before[index] ? (row.changedAt[index] ?? 0) : at))
  const periodUs = continuous ? frame.timestampUs - row.frame.timestampUs : null
  return { key, frame, periodUs, count: row.count + 1, changedAt }
}

// A remote or an error frame shares its id with data frames and is none.
function latestKey(frame: LiveFrame): string {
  const family = frame.kind === 'remote' || frame.kind === 'error' ? frame.kind : 'data'
  return `${family} ${idText(frame)}`
}
