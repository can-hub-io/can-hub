import { api, type AuditEntry } from '../api'
import { usePolling } from '../hooks'
import { Badge } from './ui/badge'
import { PollError } from './ui/poll-error'
import { DataTable, type Column } from './ui/data-table'

function statusVariant(status: number): 'success' | 'warning' | 'destructive' {
  if (status < 400) return 'success'
  if (status < 500) return 'warning'
  return 'destructive'
}

const COLUMNS: Column<AuditEntry>[] = [
  { header: 'When', render: (e) => <span className="text-gray-500">{new Date(e.at * 1000).toLocaleString()}</span>, sort: (e) => e.at },
  { header: 'Actor', render: (e) => <span className="font-medium text-gray-900">{e.actor}</span>, sort: (e) => e.actor },
  { header: 'Action', render: (e) => <span className="font-mono text-xs">{e.action}</span>, sort: (e) => e.action },
  {
    header: 'Target',
    render: (e) => <span className="font-mono text-xs">{e.target}</span>,
    sort: (e) => e.target,
    className: 'whitespace-normal break-all',
  },
  {
    header: 'Status',
    render: (e) => <Badge variant={statusVariant(e.status)}>{e.status}</Badge>,
    sort: (e) => e.status,
    search: (e) => String(e.status),
    num: true,
  },
]

export function Audit() {
  const { data, error, updatedAt } = usePolling(api.listAudit, 5000)
  if (!data && error) return <PollError error={error} updatedAt={updatedAt} />
  return (
    <div className="space-y-3">
      <PollError error={error} updatedAt={updatedAt} />
      <DataTable
        rows={data}
        columns={COLUMNS}
        rowKey={(_, index) => index}
        searchLabel="Search actor, action or target"
        emptyText="No audited actions yet."
      />
    </div>
  )
}
