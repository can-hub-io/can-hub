import { useState } from 'react'
import { api, PERMISSION, type Rejected } from '../api'
import { useAction, usePolling } from '../hooks'

type Run = ReturnType<typeof useAction>['run']
import { can, formatUptime } from '../lib'
import { Fingerprint } from './ui/fingerprint'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { ConfirmButton } from './ui/confirm'
import { DataTable, type Column } from './ui/data-table'
import { GrantDialog } from './GrantDialog'
import { PollError } from './ui/poll-error'

const COLUMNS: Column<Rejected>[] = [
  { header: 'Role', render: (r) => <Badge variant="secondary">{r.role}</Badge>, sort: (r) => r.role },
  { header: 'Name', render: (r) => <span className="font-medium text-gray-900">{r.name || '—'}</span>, sort: (r) => r.name },
  { header: 'Fingerprint', render: (r) => <Fingerprint value={r.fingerprintHex} />, search: (r) => r.fingerprintHex },
  { header: 'Origin', render: (r) => <span className="font-mono">{r.origin || '—'}</span>, sort: (r) => r.origin },
  {
    header: 'Reason',
    render: (r) => (r.reason === 'fingerprint-mismatch'
      ? <Badge variant="warning">fingerprint mismatch</Badge>
      : <Badge variant="secondary">not allowed</Badge>),
    sort: (r) => (r.reason === 'fingerprint-mismatch' ? 'fingerprint mismatch' : 'not allowed'),
  },
  { header: 'Attempts', render: (r) => r.attempts.toLocaleString(), sort: (r) => r.attempts, num: true },
  { header: 'Last seen', render: (r) => `${formatUptime(r.lastSeenSeconds)} ago`, sort: (r) => r.lastSeenSeconds, num: true },
]

export function Pending({ permissions }: { permissions: string[] }) {
  const { data, error, updatedAt, refresh } = usePolling(api.rejected)
  const action = useAction(refresh)
  const allowAcl = can(permissions, PERMISSION.aclManage)
  const [granting, setGranting] = useState<Rejected | null>(null)

  return (
    <div className="space-y-4">
      <PollError error={error} updatedAt={updatedAt} />
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}
      <p className="text-xs text-gray-500">
        Identities the hub turned away: agents and clients it does not know while it runs with
        --require-known-peers, and agents whose name is pinned to another fingerprint. An identity
        leaves the list once it connects.
      </p>

      <DataTable
        rows={data}
        columns={COLUMNS}
        rowKey={(r) => `${r.role}-${r.fingerprintHex}`}
        searchLabel="Search name, origin or fingerprint"
        actions={(r) => (
          <RejectedAction rejected={r} allowAcl={allowAcl} pending={action.pending} run={action.run} onGrant={setGranting} />
        )}
      />

      {granting && (
        <GrantDialog fingerprintHex={granting.fingerprintHex} onClose={() => { setGranting(null); refresh() }} />
      )}
    </div>
  )
}

function RejectedAction({ rejected, allowAcl, pending, run, onGrant }: {
  rejected: Rejected
  allowAcl: boolean
  pending: boolean
  run: Run
  onGrant: (rejected: Rejected) => void
}) {
  if (rejected.role === 'client') {
    if (!allowAcl) return null
    return <Button variant="outline" size="sm" disabled={pending} onClick={() => onGrant(rejected)}>Grant…</Button>
  }

  if (rejected.reason === 'fingerprint-mismatch') {
    return (
      <ConfirmButton
        variant="outline"
        size="sm"
        disabled={pending}
        title={`Replace the pin of ${rejected.name}?`}
        description="The hub knows this agent under another fingerprint. Replace it only if you re-keyed the device yourself: an impostor claiming the name looks exactly like this."
        confirmLabel="Replace pin"
        destructive
        onConfirm={() => run(() => api.pinReplace(rejected.name, rejected.fingerprintHex), `Pin for ${rejected.name} replaced`)}
      >
        Replace pin
      </ConfirmButton>
    )
  }

  return (
    <ConfirmButton
      variant="outline"
      size="sm"
      disabled={pending}
      title={`Authorize ${rejected.name}?`}
      description="Pins this fingerprint to the agent name. The agent gets in on its next retry."
      confirmLabel="Authorize"
      onConfirm={() => run(() => api.pinAdd(rejected.name, rejected.fingerprintHex), `Authorized ${rejected.name}`)}
    >
      Authorize
    </ConfirmButton>
  )
}
