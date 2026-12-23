import { useCallback, useEffect, useState } from 'react'
import { api, telemetryUrl, type AuthState, type LiveBatch, type TelemetryFrame } from './api'
import { useToast } from './components/ui/toast'

// Current auth state (bootstrap needed / authenticated / permissions).
export function useAuth() {
  const [state, setState] = useState<AuthState | null>(null)
  const reload = useCallback(async () => {
    try {
      setState(await api.authState())
    } catch {
      setState({ needsBootstrap: false, authenticated: false, user: null, permissions: [], csrfToken: null })
    }
  }, [])
  useEffect(() => {
    let active = true
    api.authState()
      .then((next) => active && setState(next))
      .catch(() => active && setState({ needsBootstrap: false, authenticated: false, user: null, permissions: [], csrfToken: null }))
    return () => {
      active = false
    }
  }, [])
  return { state, reload }
}

// Run `start` while the tab is on screen: it stops when the tab is hidden and
// starts afresh when it is shown again. Returns the final cleanup.
function whileVisible(start: () => () => void): () => void {
  let stop: (() => void) | null = null
  const follow = () => {
    if (document.hidden) {
      stop?.()
      stop = null
    } else if (!stop) {
      stop = start()
    }
  }
  follow()
  document.addEventListener('visibilitychange', follow)
  return () => {
    document.removeEventListener('visibilitychange', follow)
    stop?.()
  }
}

// Poll a fetcher on an interval while the tab is visible, exposing the latest data, any error and when
// the data last arrived (a failed poll keeps the previous data).
export function usePolling<T>(fetcher: () => Promise<T>, intervalMs = 2000) {
  const [data, setData] = useState<T | null>(null)
  const [error, setError] = useState<string | null>(null)
  const [updatedAt, setUpdatedAt] = useState<number | null>(null)
  const [version, setVersion] = useState(0)

  useEffect(() => {
    let active = true
    const load = async () => {
      try {
        const result = await fetcher()
        if (active) {
          setData(result)
          setError(null)
          setUpdatedAt(Date.now())
        }
      } catch (cause) {
        if (active) setError(cause instanceof Error ? cause.message : String(cause))
      }
    }
    const stopWatching = whileVisible(() => {
      load()
      const timer = setInterval(load, intervalMs)
      return () => clearInterval(timer)
    })
    return () => {
      active = false
      stopWatching()
    }
  }, [fetcher, intervalMs, version])

  // Trigger an immediate reload (e.g. after a mutating action).
  const refresh = useCallback(() => setVersion((v) => v + 1), [])
  return { data, error, updatedAt, refresh }
}

// Run a mutating action, surfacing failures as an inline error string instead
// of an alert(). On success the supplied refresh runs and, when the caller
// names the outcome, a toast confirms it. `pending` is true for the duration so
// callers can disable the control and stop a double submit. Resolves to whether
// it succeeded, so a dialog closes or clears its inputs only then.
export function useAction(refresh: () => void) {
  const [error, setError] = useState<string | null>(null)
  const [pending, setPending] = useState(false)
  const toast = useToast()
  const run = useCallback(
    async (action: () => Promise<void>, done?: string): Promise<boolean> => {
      setError(null)
      setPending(true)
      try {
        await action()
        refresh()
        if (done) toast(done)
        return true
      } catch (cause) {
        setError(cause instanceof Error ? cause.message : String(cause))
        return false
      } finally {
        setPending(false)
      }
    },
    [refresh, toast],
  )
  return { error, run, setError, pending }
}

export interface TelemetrySample {
  at: number
  frame: TelemetryFrame
}

// Subscribe to the telemetry WebSocket while `active` and the browser tab is
// visible, reconnecting if it drops. Returns the samples of the last
// `windowMs`, oldest first; they outlive a pause, so a chart keeps its past.
export function useTelemetry(windowMs: number, active: boolean): TelemetrySample[] {
  const [samples, setSamples] = useState<TelemetrySample[]>([])

  useEffect(() => {
    if (!active) return
    const keep = (frame: TelemetryFrame) => {
      const at = Date.now()
      setSamples((current) => [...current.filter((sample) => at - sample.at <= windowMs), { at, frame }])
    }
    return whileVisible(() => connectTelemetry(keep))
  }, [windowMs, active])

  return samples
}

const connectTelemetry = (onFrame: (frame: TelemetryFrame) => void) => keepSocket(telemetryUrl(), { onMessage: onFrame })

export type LiveConnection = { state: 'idle' | 'connecting' | 'open' } | { state: 'lost'; reason: string }

// Follow one live view while `url` is set and the tab is visible. `onBatch`
// gets every batch and `onInterrupted` tells that frames may be missing before
// the next one; both must be stable.
export function useLiveFrames(url: string | null, onBatch: (batch: LiveBatch) => void, onInterrupted: () => void): LiveConnection {
  const [connection, setConnection] = useState<LiveConnection>({ state: 'connecting' })

  useEffect(() => {
    if (!url) return
    return whileVisible(() => {
      setConnection({ state: 'connecting' })
      const stop = keepSocket<LiveBatch>(url, {
        onMessage: onBatch,
        onOpen: () => setConnection({ state: 'open' }),
        onLost: (reason) => {
          setConnection({ state: 'lost', reason: reason || 'the panel is not responding' })
          onInterrupted()
        },
      })
      return () => {
        stop()
        onInterrupted()
      }
    })
  }, [url, onBatch, onInterrupted])

  return url ? connection : { state: 'idle' }
}

interface SocketEvents<T> {
  onMessage: (message: T) => void
  onOpen?: () => void
  onLost?: (reason: string) => void
}

// Hold a WebSocket of JSON messages open, reconnecting when it drops, until the
// returned cleanup runs.
function keepSocket<T>(url: string, { onMessage, onOpen, onLost }: SocketEvents<T>): () => void {
  let closed = false
  let socket: WebSocket | null = null
  let retry: ReturnType<typeof setTimeout> | undefined

  const connect = () => {
    socket = new WebSocket(url)
    socket.onopen = () => !closed && onOpen?.()
    socket.onmessage = (event) => {
      if (closed) return
      try {
        onMessage(JSON.parse(event.data) as T)
      } catch {
        // ignore a malformed message
      }
    }
    socket.onclose = (event) => {
      if (closed) return
      onLost?.(event.reason)
      retry = setTimeout(connect, 2000)
    }
    socket.onerror = () => socket?.close()
  }
  connect()

  return () => {
    closed = true
    clearTimeout(retry)
    socket?.close()
  }
}

const TICK_MS = 1000

// The current time, refreshed every second while `active`.
export function useNow(active: boolean): number {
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
