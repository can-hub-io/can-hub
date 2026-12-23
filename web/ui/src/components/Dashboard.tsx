import { api, type Interface, type InterfaceRate, type Status, type TelemetryFrame, type TransactionRow } from '../api'
import { useNow, usePolling, type TelemetrySample } from '../hooks'
import { formatBytes, formatUptime, MODE_LABELS, peerId, TELEMETRY_WINDOW_MS } from '../lib'
import { cn } from '../lib/utils'
import { Badge } from './ui/badge'
import { Card } from './ui/card'
import { DataTable, type Column } from './ui/data-table'
import { Sparkline, type Point } from './ui/sparkline'

// A rate older than this is no longer the current one.
const STALE_MS = 5_000

const TRANSACTION_COLUMNS: Column<TransactionRow>[] = [
  { header: 'Interface', render: (row) => <span className="font-mono text-gray-800">{row.interface}</span>, sort: (row) => row.interface },
  { header: 'Client', render: (row) => <span className="font-mono text-gray-800">{clientOf(row)}</span>, sort: clientOf },
  { header: 'State', render: (row) => <Badge variant={row.state === 'active' ? 'success' : 'warning'}>{row.state}</Badge>, sort: (row) => row.state },
  { header: 'Lease', render: (row) => (row.exclusive ? 'yes' : 'no'), sort: (row) => (row.exclusive ? 'yes' : 'no') },
  { header: 'Steps', render: (row) => row.completedSteps.toLocaleString(), sort: (row) => row.completedSteps, num: true },
  { header: 'In flight', render: (row) => formatBytes(row.bytesInFlight), sort: (row) => row.bytesInFlight, num: true },
  { header: 'Age', render: (row) => formatUptime(Math.floor(row.ageMs / 1000)), sort: (row) => row.ageMs, num: true },
  {
    header: 'Last progress',
    render: (row) => (row.progressAgeMs == null ? '—' : `${(row.progressAgeMs / 1000).toFixed(1)} s ago`),
    sort: (row) => row.progressAgeMs,
    num: true,
  },
]

export function Dashboard({ status, pendingCount, samples }: {
  status: Status | null
  pendingCount: number | null
  samples: TelemetrySample[]
}) {
  const now = useNow(true)
  const last = samples[samples.length - 1]
  const frame = last?.frame ?? null
  const live = last !== undefined && now - last.at < STALE_MS

  return (
    <div className="space-y-6">
      <Counts status={status} pendingCount={pendingCount} />
      <Traffic samples={samples} rates={live ? last.frame.rates : null} now={now} />
      <InterfaceTraffic samples={samples} frame={frame} live={live} now={now} />
      <Transactions frame={frame} live={live} />
    </div>
  )
}

function Counts({ status, pendingCount }: { status: Status | null; pendingCount: number | null }) {
  const groups = status?.groupCount ?? 0
  const figures = [
    { label: 'Agents', value: status?.agentCount },
    { label: 'Clients', value: status?.clientCount },
    { label: 'Interfaces', value: status?.interfaceCount, note: groups > 0 ? `${groups} bridge group${groups === 1 ? '' : 's'}` : '' },
    pendingCount === null
      ? { label: 'Peers', value: status?.peerCount }
      : { label: 'Pending', value: pendingCount, note: pendingCount > 0 ? 'waiting for approval' : '' },
  ]
  return (
    <Card className="grid grid-cols-2 gap-px overflow-hidden bg-gray-100 sm:grid-cols-4">
      {figures.map((figure) => <Figure key={figure.label} {...figure} />)}
    </Card>
  )
}

function Figure({ label, value, note }: { label: string; value: string | number | undefined; note?: string }) {
  return (
    <div className="bg-white px-5 py-3.5">
      <div className="text-sm text-gray-600">{label}</div>
      <div className="text-xl font-semibold tabular-nums text-gray-900">{value?.toLocaleString() ?? '—'}</div>
      {note && <div className="text-xs text-gray-500">{note}</div>}
    </div>
  )
}

type RateKey = keyof TelemetryFrame['rates']

const RATES: { key: RateKey; label: string; className: string }[] = [
  { key: 'receivedPerS', label: 'Received', className: 'text-primary-600' },
  { key: 'forwardedPerS', label: 'Forwarded', className: 'text-primary-600' },
  { key: 'droppedPerS', label: 'Dropped', className: 'text-amber-700' },
  { key: 'unroutablePerS', label: 'Unroutable', className: 'text-gray-500' },
]

function Traffic({ samples, rates, now }: { samples: TelemetrySample[]; rates: TelemetryFrame['rates'] | null; now: number }) {
  return (
    <section>
      <div className="mb-3 flex items-baseline justify-between">
        <h2 className="text-base font-semibold text-gray-900">Traffic</h2>
        <span className="text-sm text-gray-600">Last 60 seconds</span>
      </div>
      <div className="grid grid-cols-1 gap-3 sm:grid-cols-2 xl:grid-cols-4">
        {RATES.map(({ key, label, className }) => {
          const points = samples.map(({ at, frame }) => ({ at, value: frame.rates[key] }))
          return (
            <Card key={key} className="overflow-hidden">
              <div className="px-4 pb-2 pt-4">
                <div className="text-sm text-gray-600">{label}</div>
                <div className="flex items-baseline gap-1.5">
                  <span className="text-2xl font-semibold tabular-nums text-gray-900">{rates ? rateText(rates[key]) : '—'}</span>
                  <span className="text-sm text-gray-600">frames/s</span>
                </div>
                <div className="text-xs text-gray-500">{peakText(points, now)}</div>
              </div>
              <Sparkline points={points} now={now} windowMs={TELEMETRY_WINDOW_MS} height={48} className={cn('block', className)} filled />
            </Card>
          )
        })}
      </div>
    </section>
  )
}

type InterfaceTrafficRow = InterfaceRate & { points: Point[]; details?: Interface; live: boolean; now: number }

const INTERFACE_COLUMNS: Column<InterfaceTrafficRow>[] = [
  {
    header: 'Interface',
    render: (row) => <span className="font-mono text-gray-800">{row.agentName}/{row.interfaceName}</span>,
    sort: (row) => `${row.agentName}/${row.interfaceName}`,
  },
  {
    header: 'Mode',
    render: (row) => (modeOf(row) ? <Badge variant="secondary">{modeOf(row)}</Badge> : <span className="text-gray-400">—</span>),
    sort: modeOf,
  },
  {
    header: 'Last minute',
    render: (row) => (
      <div className="w-36">
        <Sparkline points={row.points} now={row.now} windowMs={TELEMETRY_WINDOW_MS} height={24} className="block text-primary-600" />
      </div>
    ),
  },
  { header: 'Frames /s', render: (row) => (row.live ? rateText(row.framesPerS) : '—'), sort: (row) => row.framesPerS, num: true },
  { header: 'Frames', render: (row) => row.framesReceived.toLocaleString(), sort: (row) => row.framesReceived, num: true },
  { header: 'TX dropped', render: (row) => row.details?.txDropped.toLocaleString() ?? '—', sort: (row) => row.details?.txDropped, num: true },
]

function InterfaceTraffic({ samples, frame, live, now }: {
  samples: TelemetrySample[]
  frame: TelemetryFrame | null
  live: boolean
  now: number
}) {
  const { data: interfaces } = usePolling(api.interfaces)
  const rows = frame && trafficRows(frame, samples, interfaces ?? []).map((row) => ({ ...row, live, now }))
  return (
    <section>
      <h2 className="mb-3 text-base font-semibold text-gray-900">Interfaces</h2>
      <DataTable rows={rows} columns={INTERFACE_COLUMNS} rowKey={(row) => row.interfaceId} loadingText="Waiting for telemetry…" />
    </section>
  )
}

function Transactions({ frame, live }: { frame: TelemetryFrame | null; live: boolean }) {
  const kpis = frame?.transactions
  return (
    <section>
      <h2 className="mb-3 text-base font-semibold text-gray-900">Transactions</h2>
      <Card className="mb-3 grid grid-cols-2 gap-px overflow-hidden bg-gray-100 sm:grid-cols-4">
        <Figure label="Active" value={kpis?.active} />
        <Figure label="Steps per second" value={live && kpis ? rateText(kpis.stepsPerS) : undefined} />
        <Figure label="Finished well" value={kpis?.successRatio == null ? undefined : `${(kpis.successRatio * 100).toFixed(1)} %`} />
        <Figure label="Lease drops" value={kpis?.leaseDrops} />
      </Card>
      <DataTable
        rows={frame?.transactionsInFlight ?? null}
        columns={TRANSACTION_COLUMNS}
        rowKey={(row) => `${row.interface}-${row.clientPeerId}`}
        loadingText="Waiting for telemetry…"
        emptyText="No transactions in flight"
      />
    </section>
  )
}

function trafficRows(frame: TelemetryFrame, samples: TelemetrySample[], interfaces: Interface[]): Omit<InterfaceTrafficRow, 'live' | 'now'>[] {
  const detailsById = new Map(interfaces.map((details) => [details.interfaceId, details]))
  const pointsById = new Map<number, Point[]>(frame.interfaces.map((row) => [row.interfaceId, []]))
  for (const sample of samples) {
    for (const row of sample.frame.interfaces) {
      pointsById.get(row.interfaceId)?.push({ at: sample.at, value: row.framesPerS })
    }
  }
  return frame.interfaces.map((row) => ({
    ...row,
    points: pointsById.get(row.interfaceId) ?? [],
    details: detailsById.get(row.interfaceId),
  }))
}

function modeOf(row: InterfaceTrafficRow): string {
  return row.details ? MODE_LABELS[row.details.mode] : ''
}

const WHOLE_FROM = 10

function rateText(value: number): string {
  if (value > 0 && value < WHOLE_FROM) return value.toFixed(1)
  return Math.round(value).toLocaleString()
}

function peakText(points: Point[], now: number): string {
  if (points.length === 0) return 'waiting for data'
  const peak = points.reduce((highest, point) => (point.value >= highest.value ? point : highest))
  if (peak.value === 0) return 'none in the last minute'
  return `peak ${rateText(peak.value)}, ${Math.max(0, Math.round((now - peak.at) / 1000))} s ago`
}

function clientOf(row: TransactionRow): string {
  if (row.clientPeerId === 0) return '— (left)'
  return row.clientName ? `${peerId(row.clientPeerId)} ${row.clientName}` : peerId(row.clientPeerId)
}
