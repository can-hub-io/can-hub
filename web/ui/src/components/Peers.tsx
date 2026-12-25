import { api, PERMISSION, type Peer } from '../api'
import { can, formatUptime, peerId } from '../lib'
import { Fingerprint } from './ui/fingerprint'
import { Badge } from './ui/badge'
import { ConfirmButton } from './ui/confirm'
import { DataView } from './DataView'
import { type Column } from './ui/data-table'

export function Peers({ permissions }: { permissions: string[] }) {
  const allowKick = can(permissions, PERMISSION.peersKick)
  const columns: Column<Peer>[] = [
    { header: 'Peer', render: (r) => <span className="font-mono">{peerId(r.peerId)}</span>, sort: (r) => r.peerId, search: (r) => peerId(r.peerId) },
    { header: 'Name', render: (r) => r.agentName || '—', sort: (r) => r.agentName },
    { header: 'Role', render: (r) => r.role, sort: (r) => r.role },
    { header: 'Transport', render: (r) => <Badge variant="outline">{r.transport}</Badge>, sort: (r) => r.transport },
    { header: 'Version', render: (r) => r.softwareVersion || '—', sort: (r) => r.softwareVersion },
    { header: 'Origin', render: (r) => <span className="font-mono text-xs">{r.origin || '—'}</span>, sort: (r) => r.origin },
    { header: 'Uptime', render: (r) => formatUptime(r.uptimeSeconds), sort: (r) => r.uptimeSeconds, num: true },
    { header: 'Fingerprint', render: (r) => <Fingerprint value={r.fingerprintHex} />, search: (r) => r.fingerprintHex },
    { header: 'Forwarded', render: (r) => r.framesForwarded.toLocaleString(), sort: (r) => r.framesForwarded, num: true },
    { header: 'Dropped', render: (r) => r.framesDropped.toLocaleString(), sort: (r) => r.framesDropped, num: true },
  ]
  return (
    <DataView<Peer>
      fetcher={api.peers}
      rowKey={(r) => r.peerId}
      columns={columns}
      searchLabel="Search name, origin or fingerprint"
      actions={
        allowKick
          ? (r, run, pending) => (
              <ConfirmButton
                variant="outline"
                size="sm"
                disabled={pending}
                title={`Kick peer ${peerId(r.peerId)}?`}
                description="The connection is dropped immediately; the peer may reconnect."
                confirmLabel="Kick"
                destructive
                onConfirm={() => run(() => api.kickPeer(r.peerId), `Peer ${peerId(r.peerId)} kicked`)}
              >
                Kick
              </ConfirmButton>
            )
          : undefined
      }
    />
  )
}
