import { useCallback, useEffect, useState } from 'react'
import { api, telemetryUrl, type AuthState, type TelemetryFrame } from './api'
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

// Subscribe to the telemetry WebSocket while the tab is visible, reconnecting
// if it drops. Returns the latest frame and whether the socket is currently
// connected.
export function useTelemetry() {
  const [frame, setFrame] = useState<TelemetryFrame | null>(null)
  const [connected, setConnected] = useState(false)

  useEffect(() => whileVisible(() => openTelemetry(setFrame, setConnected)), [])

  return { frame, connected }
}

function openTelemetry(onFrame: (frame: TelemetryFrame) => void, onConnected: (connected: boolean) => void): () => void {
  let closed = false
  let socket: WebSocket | null = null
  let retry: ReturnType<typeof setTimeout> | undefined

  const connect = () => {
    socket = new WebSocket(telemetryUrl())
    socket.onopen = () => !closed && onConnected(true)
    socket.onmessage = (event) => {
      try {
        onFrame(JSON.parse(event.data) as TelemetryFrame)
      } catch {
        // ignore malformed frame
      }
    }
    socket.onclose = () => {
      if (closed) return
      onConnected(false)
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
