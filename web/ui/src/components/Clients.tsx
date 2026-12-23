import { useMemo, useState } from 'react'
import { api, PERMISSION, type Client, type Peer } from '../api'
import { usePolling } from '../hooks'
import { can, peerId } from '../lib'
import { Fingerprint } from './ui/fingerprint'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { PollError } from './ui/poll-error'
import { DataTable, type Column } from './ui/data-table'
import { GrantDialog } from './GrantDialog'

type ClientRow = Client & { fingerprint?: string }

const COLUMNS: Column<ClientRow>[] = [
  { header: 'Peer', render: (c) => <span className="font-mono">{peerId(c.peerId)}</span>, sort: (c) => c.peerId, search: (c) => peerId(c.peerId) },
  { header: 'Subject', render: (c) => <Fingerprint value={c.fingerprint} />, search: (c) => c.fingerprint ?? '' },
  { header: 'Interface', render: (c) => busOf(c) || '—', sort: busOf },
  { header: 'Channel', render: (c) => c.channel ?? <Badge variant="secondary">idle</Badge>, sort: (c) => c.channel, num: true },
  { header: 'Forwarded', render: (c) => c.framesForwarded.toLocaleString(), sort: (c) => c.framesForwarded, num: true },
  { header: 'Dropped', render: (c) => c.framesDropped.toLocaleString(), sort: (c) => c.framesDropped, num: true },
]

export function Clients({ permissions }: { permissions: string[] }) {
  const clients = usePolling(api.clients)
  const peers = usePolling(api.peers)
  const allowAcl = can(permissions, PERMISSION.aclManage)
  const [granting, setGranting] = useState<ClientRow | null>(null)
  const peerList = peers.data
  const rows = useMemo(() => clients.data && withFingerprints(clients.data, peerList ?? []), [clients.data, peerList])

  if (!clients.data && clients.error) return <PollError error={clients.error} updatedAt={clients.updatedAt} />

  return (
    <div className="space-y-3">
      <PollError error={clients.error} updatedAt={clients.updatedAt} />
      <DataTable
        rows={rows}
        columns={COLUMNS}
        rowKey={(c) => `${c.peerId}-${c.interfaceId}-${c.channel}`}
        searchLabel="Search bus or fingerprint"
        actions={!allowAcl ? undefined : (c) => c.agentName && c.fingerprint && (
          <Button variant="outline" size="sm" onClick={() => setGranting(c)}>Grant</Button>
        )}
      />

      {granting && (
        <GrantDialog
          agentName={granting.agentName}
          interfaceName={granting.interfaceName}
          fingerprintHex={granting.fingerprint}
          onClose={() => setGranting(null)}
        />
      )}
    </div>
  )
}

function busOf(client: Client): string {
  return client.agentName ? `${client.agentName}/${client.interfaceName}` : ''
}

function withFingerprints(clients: Client[], peers: Peer[]): ClientRow[] {
  const fingerprintOf = new Map(peers.map((peer) => [peer.peerId, peer.fingerprintHex]))
  return clients.map((client) => ({ ...client, fingerprint: fingerprintOf.get(client.peerId) }))
}
