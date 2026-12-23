import { api, type InterfaceRate, type TelemetryFrame, type TransactionRow } from '../api'
import { usePolling, useTelemetry } from '../hooks'
import { formatBytes, formatUptime, peerId } from '../lib'
import { Badge } from './ui/badge'
import { Card } from './ui/card'
import { DataTable, type Column } from './ui/data-table'
import { PollError } from './ui/poll-error'

function LiveDot({ connected }: { connected: boolean }) {
  return (
    <span
      className={`inline-block h-2 w-2 rounded-full ${connected ? 'bg-green-500' : 'bg-gray-300'}`}
      title={connected ? 'connected' : 'offline'}
    />
  )
}

function Stat({ label, value }: { label: string; value: string }) {
  return (
    <Card className="p-4">
      <div className="text-2xl font-semibold tabular-nums text-gray-900">{value}</div>
      <div className="mt-0.5 text-sm text-gray-500">{label}</div>
    </Card>
  )
}

function interfacesLabel(groupCount: number): string {
  if (groupCount === 0) return 'Interfaces'
  return `Interfaces · ${groupCount} bridge group${groupCount === 1 ? '' : 's'}`
}

const INTERFACE_COLUMNS: Column<InterfaceRate>[] = [
  {
    header: 'Interface',
    render: (row) => <span className="font-mono text-gray-800">{row.agentName}/{row.interfaceName}</span>,
    sort: (row) => `${row.agentName}/${row.interfaceName}`,
  },
  { header: 'Frames', render: (row) => row.framesReceived.toLocaleString(), sort: (row) => row.framesReceived, num: true },
  { header: 'Frames /s', render: (row) => row.framesPerS.toFixed(1), sort: (row) => row.framesPerS, num: true },
]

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

export function Dashboard() {
  const { frame, connected } = useTelemetry()
  const { data: status, error, updatedAt } = usePolling(api.status)

  const counts: [string, string][] = [
    ['Peers', status ? String(status.peerCount) : '—'],
    ['Agents', status ? String(status.agentCount) : '—'],
    ['Clients', status ? String(status.clientCount) : '—'],
    [interfacesLabel(status?.groupCount ?? 0), status ? String(status.interfaceCount) : '—'],
  ]
  const rates: [string, number | undefined][] = [
    ['Received /s', frame?.rates.receivedPerS],
    ['Forwarded /s', frame?.rates.forwardedPerS],
    ['Dropped /s', frame?.rates.droppedPerS],
    ['Unroutable /s', frame?.rates.unroutablePerS],
  ]

  return (
    <div className="space-y-6">
      <PollError error={error} updatedAt={updatedAt} />

      <div className="grid grid-cols-2 gap-3 sm:grid-cols-4">
        {counts.map(([label, value]) => <Stat key={label} label={label} value={value} />)}
      </div>

      <div>
        <h2 className="mb-2 flex items-center gap-2 text-base font-semibold text-gray-900">
          Live rates
          <LiveDot connected={connected} />
        </h2>
        <div className="grid grid-cols-2 gap-3 sm:grid-cols-4">
          {rates.map(([label, value]) => (
            <Stat key={label} label={label} value={value === undefined ? '—' : value.toFixed(1)} />
          ))}
        </div>
      </div>

      <Transactions frame={frame} connected={connected} />

      <div>
        <h2 className="mb-2 text-base font-semibold text-gray-900">Per-interface throughput</h2>
        <DataTable
          rows={frame?.interfaces ?? null}
          columns={INTERFACE_COLUMNS}
          rowKey={(row) => row.interfaceId}
          loadingText="Waiting for telemetry…"
        />
      </div>
    </div>
  )
}

function Transactions({ frame, connected }: { frame: TelemetryFrame | null; connected: boolean }) {
  const kpis = frame?.transactions
  const stats: [string, string][] = [
    ['Active', kpis ? String(kpis.active) : '—'],
    ['Steps /s', kpis ? kpis.stepsPerS.toFixed(1) : '—'],
    ['Success', kpis?.successRatio == null ? '—' : `${(kpis.successRatio * 100).toFixed(1)} %`],
    ['Lease drops', kpis ? kpis.leaseDrops.toLocaleString() : '—'],
  ]

  return (
    <div>
      <h2 className="mb-2 flex items-center gap-2 text-base font-semibold text-gray-900">
        Transactions
        <LiveDot connected={connected} />
      </h2>
      <div className="grid grid-cols-2 gap-3 sm:grid-cols-4">
        {stats.map(([label, value]) => <Stat key={label} label={label} value={value} />)}
      </div>

      <h3 className="mb-2 mt-4 text-sm font-semibold text-gray-700">In flight</h3>
      <DataTable
        rows={frame?.transactionsInFlight ?? null}
        columns={TRANSACTION_COLUMNS}
        rowKey={(row) => `${row.interface}-${row.clientPeerId}`}
        loadingText="Waiting for telemetry…"
        emptyText="No transactions in flight"
      />
    </div>
  )
}

function clientOf(row: TransactionRow): string {
  if (row.clientPeerId === 0) return '— (left)'
  return row.clientName ? `${peerId(row.clientPeerId)} ${row.clientName}` : peerId(row.clientPeerId)
}
