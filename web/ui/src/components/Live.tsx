import { memo, useCallback, useMemo, useReducer, useState } from 'react'
import { api, liveFramesUrl, type BridgeEndpoint, type CanFilter, type LiveBatch, type LiveFrame } from '../api'
import { useLiveFrames, useNow, usePolling, type LiveConnection } from '../hooks'
import { selectClass } from '../lib'
import { endpointOf, filtersOf, nameOf } from '../lib/bridges'
import {
  bytesOf, EMPTY_LIVE, framesPerSecond, idText, intervalText, RECENT_MAX, reduceLive, timeText,
  type LatestRow, type LiveState, type RecentRow,
} from '../lib/live'
import { cn } from '../lib/utils'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { DataTable, type Column } from './ui/data-table'
import { Field } from './ui/field'
import { Input } from './ui/input'
import { PollError } from './ui/poll-error'
import { Table, Tbody, Td, Th, Thead, Tr } from './ui/table'

type View = 'latest' | 'all'

const VIEWS: { id: View; label: string }[] = [
  { id: 'latest', label: 'Latest per id' },
  { id: 'all', label: 'All frames' },
]

const KIND_LABELS: Record<LiveFrame['kind'], string> = { classic: 'classic', fd: 'CAN FD', remote: 'remote', error: 'error' }

const NO_FILTERS: CanFilter[] = []

// How long a byte stays marked after it changed.
const HIGHLIGHT_MS = 1000

export function Live() {
  const { data: buses, error, updatedAt } = usePolling(api.liveBuses)
  const [busName, setBusName] = useState('')
  const [filters, setFilters] = useState<CanFilter[]>(NO_FILTERS)
  const [paused, setPaused] = useState(false)
  const [view, setView] = useState<View>('latest')
  const [live, dispatch] = useReducer(reduceLive, EMPTY_LIVE)

  const url = useMemo(() => {
    const bus = endpointOf(busName)
    return bus && !paused ? liveFramesUrl(bus, filters) : null
  }, [busName, filters, paused])
  const receive = useCallback((batch: LiveBatch) => dispatch({ type: 'batch', batch, at: Date.now() }), [])
  const interrupt = useCallback(() => dispatch({ type: 'interrupted' }), [])
  const connection = useLiveFrames(url, receive, interrupt)
  const offline = buses !== null && !buses.some((bus) => nameOf(bus) === busName)
  const clear = () => dispatch({ type: 'cleared' })

  return (
    <div className="space-y-4">
      <PollError error={error} updatedAt={updatedAt} />
      <div className="flex flex-wrap items-start gap-x-4 gap-y-3">
        <BusField buses={buses} value={busName} onChange={(name) => { setBusName(name); clear() }} />
        <IdsField onApply={(next) => { setFilters(next); clear() }} />
        <ViewSwitch view={view} onChange={setView} />
        <div className="flex gap-2 sm:pt-[26px]">
          <Button variant="outline" disabled={!busName} onClick={() => setPaused(!paused)}>{paused ? 'Resume' : 'Pause'}</Button>
          <Button variant="outline" disabled={live.total === 0} onClick={clear}>Clear</Button>
        </div>
      </div>
      {busName === '' ? (
        <p className="text-sm text-gray-600">Choose a bus to see its frames. This view only reads: nothing is sent to the bus.</p>
      ) : (
        <Frames live={live} view={view} paused={paused} offline={offline} connection={connection} />
      )}
    </div>
  )
}

function BusField({ buses, value, onChange }: { buses: BridgeEndpoint[] | null; value: string; onChange: (name: string) => void }) {
  const names = (buses ?? []).map(nameOf)
  const listed = value === '' || names.includes(value) ? names : [value, ...names]
  return (
    <Field label="Bus">
      {(id) => (
        <select id={id} className={cn(selectClass, 'min-w-56')} value={value} onChange={(event) => onChange(event.target.value)}>
          <option value="" disabled>Choose…</option>
          {listed.map((name) => <option key={name} value={name}>{name}</option>)}
        </select>
      )}
    </Field>
  )
}

function IdsField({ onApply }: { onApply: (filters: CanFilter[]) => void }) {
  const [text, setText] = useState('')
  const [applied, setApplied] = useState('')
  const [error, setError] = useState<string | null>(null)

  const apply = () => {
    if (text === applied) return
    const filters = filtersOf(text)
    if (typeof filters === 'string') {
      setError(filters)
      return
    }
    setError(null)
    setApplied(text)
    onApply(filters)
  }
  return (
    <form onSubmit={(event) => { event.preventDefault(); apply() }}>
      <Field label="CAN ids" hint="In hex, id or id:mask. Empty for all." error={error}>
        {(id) => (
          <Input
            id={id}
            className="w-56 font-mono"
            placeholder="100 200:700"
            value={text}
            onChange={(event) => setText(event.target.value)}
            onBlur={apply}
          />
        )}
      </Field>
    </form>
  )
}

function ViewSwitch({ view, onChange }: { view: View; onChange: (view: View) => void }) {
  return (
    <div role="group" aria-label="Show" className="space-y-1.5">
      <span className="block text-sm font-medium text-gray-800">Show</span>
      <div className="flex h-9 divide-x divide-gray-300 overflow-hidden rounded-md border border-gray-300">
        {VIEWS.map(({ id, label }) => (
          <button
            key={id}
            type="button"
            aria-pressed={view === id}
            className={cn('px-3 text-sm', view === id ? 'bg-primary-50 font-semibold text-primary-700' : 'bg-white text-gray-700 hover:bg-gray-50')}
            onClick={() => onChange(id)}
          >
            {label}
          </button>
        ))}
      </div>
    </div>
  )
}

function Frames({ live, view, paused, offline, connection }: {
  live: LiveState
  view: View
  paused: boolean
  offline: boolean
  connection: LiveConnection
}) {
  const now = useNow(!paused)
  return (
    <div className="space-y-3">
      <div className="flex flex-wrap items-center gap-x-6 gap-y-1 text-sm text-gray-600">
        <span role="status" className={cn('font-medium', offline || connection.state === 'lost' ? 'text-red-700' : 'text-gray-900')}>
          {statusText(connection, paused, offline)}
        </span>
        {connection.state === 'open' && <span>{framesPerSecond(live.arrivals, now).toLocaleString()} frames/s</span>}
        <span>{view === 'latest' ? `${live.latest.size} ids` : `Newest first, last ${RECENT_MAX.toLocaleString()} kept`}</span>
        <span className={cn(live.lost > 0 && 'font-medium text-amber-700')}>
          {live.lost.toLocaleString()} frames lost on the way to this page
        </span>
        <span>{view === 'latest' ? 'Bytes that just changed are highlighted' : 'Times come from the clock of the agent'}</span>
      </div>
      {view === 'latest' ? <LatestTable live={live} now={now} /> : <RecentTable rows={live.recent} />}
    </div>
  )
}

function statusText(connection: LiveConnection, paused: boolean, offline: boolean): string {
  if (paused) return 'Paused'
  if (connection.state === 'lost') return `Not receiving: ${connection.reason}. Retrying…`
  if (offline) return 'The bus is not connected. Waiting for it…'
  return connection.state === 'open' ? 'Receiving' : 'Connecting…'
}

function LatestTable({ live, now }: { live: LiveState; now: number }) {
  const rows = useMemo(() => [...live.latest.values()].sort((a, b) => a.frame.canId - b.frame.canId), [live.latest])
  const newest = Math.max(now, live.arrivals[live.arrivals.length - 1]?.at ?? 0)
  const columns: Column<LatestRow>[] = [
    { header: 'CAN id', render: (row) => <Mono>{idText(row.frame)}</Mono>, sort: (row) => row.frame.canId },
    { header: 'Last seen', render: (row) => <Mono>{timeText(row.frame.timestampUs, 3)}</Mono>, sort: (row) => row.frame.timestampUs },
    { header: 'Type', render: (row) => <Kind kind={row.frame.kind} /> },
    { header: 'Length', render: (row) => row.frame.length, num: true },
    {
      header: 'Data',
      className: 'w-full whitespace-normal',
      render: (row) => <Data frame={row.frame} isChanged={(index) => newest - (row.changedAt[index] ?? 0) < HIGHLIGHT_MS} />,
    },
    { header: 'Period', render: (row) => intervalText(row.periodUs), num: true },
    { header: 'Count', render: (row) => row.count.toLocaleString(), sort: (row) => row.count, num: true },
  ]
  return <DataTable rows={rows} columns={columns} rowKey={(row) => row.key} emptyText="No frames yet." />
}

function RecentTable({ rows }: { rows: RecentRow[] }) {
  return (
    <Table>
      <Thead>
        <Tr className="hover:bg-transparent">
          <Th>Time</Th>
          <Th className="text-right">Since previous</Th>
          <Th>CAN id</Th>
          <Th>Type</Th>
          <Th className="text-right">Length</Th>
          <Th className="w-full">Data</Th>
        </Tr>
      </Thead>
      <Tbody>
        {rows.map((row) => <RecentFrame key={row.key} row={row} />)}
        {rows.length === 0 && (
          <Tr className="hover:bg-transparent"><Td colSpan={6} className="text-gray-500">No frames yet.</Td></Tr>
        )}
      </Tbody>
    </Table>
  )
}

const RecentFrame = memo(function RecentFrame({ row }: { row: RecentRow }) {
  return (
    <Tr>
      <Td><Mono>{timeText(row.frame.timestampUs, 6)}</Mono></Td>
      <Td className="text-right tabular-nums">{intervalText(row.sinceUs)}</Td>
      <Td><Mono>{idText(row.frame)}</Mono></Td>
      <Td><Kind kind={row.frame.kind} /></Td>
      <Td className="text-right tabular-nums">{row.frame.length}</Td>
      <Td className="whitespace-normal"><Data frame={row.frame} /></Td>
    </Tr>
  )
})

function Mono({ children }: { children: string }) {
  return <span className="font-mono text-gray-900">{children}</span>
}

function Kind({ kind }: { kind: LiveFrame['kind'] }) {
  return <Badge variant={kind === 'error' ? 'destructive' : 'secondary'}>{KIND_LABELS[kind]}</Badge>
}

function Data({ frame, isChanged }: { frame: LiveFrame; isChanged?: (index: number) => boolean }) {
  return (
    <span className="inline-block min-w-56 font-mono text-gray-900">
      {bytesOf(frame).map((byte, index) => (
        <span key={index} className={cn('mr-1 inline-block rounded px-0.5', isChanged?.(index) && 'bg-amber-200')}>{byte}</span>
      ))}
    </span>
  )
}
