import { useMemo } from 'react'
import { api, PERMISSION, type Agent, type Peer } from '../api'
import { useAction, usePolling } from '../hooks'
import { can, peerId, transportOf } from '../lib'
import { Fingerprint } from './ui/fingerprint'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { ConfirmButton } from './ui/confirm'
import { PollError } from './ui/poll-error'
import { DataTable, type Column } from './ui/data-table'

type AgentRow = Agent & { softwareVersion?: string }

const COLUMNS: Column<AgentRow>[] = [
  { header: 'Agent', render: (a) => <span className="font-medium text-gray-900">{a.agentName}</span>, sort: (a) => a.agentName },
  { header: 'Peer', render: (a) => <span className="font-mono">{peerId(a.peerId)}</span>, sort: (a) => a.peerId, search: (a) => peerId(a.peerId) },
  { header: 'Transport', render: (a) => <Badge variant="outline">{transportOf(a.peerId)}</Badge>, sort: (a) => transportOf(a.peerId) },
  { header: 'Version', render: (a) => a.softwareVersion || '—', sort: (a) => a.softwareVersion ?? '' },
  { header: 'Interfaces', render: (a) => a.interfaceCount, sort: (a) => a.interfaceCount, num: true },
  { header: 'Fingerprint', render: (a) => <Fingerprint value={a.fingerprintHex} />, search: (a) => a.fingerprintHex },
  {
    header: 'Pinned',
    render: (a) => (a.pinned ? <Badge variant="success">pinned</Badge> : <Badge variant="secondary">unpinned</Badge>),
    sort: (a) => (a.pinned ? 'pinned' : 'unpinned'),
  },
]

export function Agents({ permissions }: { permissions: string[] }) {
  const agents = usePolling(api.agents)
  const peers = usePolling(api.peers)
  const action = useAction(agents.refresh)
  const allowKick = can(permissions, PERMISSION.peersKick)
  const allowPin = can(permissions, PERMISSION.pinsManage)
  const peerList = peers.data
  const rows = useMemo(() => agents.data && withVersions(agents.data, peerList ?? []), [agents.data, peerList])

  if (!agents.data && agents.error) return <PollError error={agents.error} updatedAt={agents.updatedAt} />

  return (
    <div className="space-y-3">
      <PollError error={agents.error} updatedAt={agents.updatedAt} />
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}
      <DataTable
        rows={rows}
        columns={COLUMNS}
        rowKey={(a) => a.peerId}
        searchLabel="Search agent or fingerprint"
        actions={!allowKick && !allowPin ? undefined : (a) => (
          <>
            {allowPin && !a.pinned && a.fingerprintHex && (
              <Button size="sm" disabled={action.pending} onClick={() => action.run(() => api.pinAdd(a.agentName, a.fingerprintHex), `Pinned ${a.agentName}`)}>
                Pin
              </Button>
            )}
            {allowKick && (
              <ConfirmButton
                variant="outline"
                size="sm"
                disabled={action.pending}
                title={`Kick agent ${a.agentName}?`}
                description="Every client channel on this agent's interfaces drops until it reconnects."
                confirmLabel="Kick"
                destructive
                onConfirm={() => action.run(() => api.kickAgent(a.agentName), `Agent ${a.agentName} kicked`)}
              >
                Kick
              </ConfirmButton>
            )}
          </>
        )}
      />
    </div>
  )
}

function withVersions(agents: Agent[], peers: Peer[]): AgentRow[] {
  const versionOf = new Map(peers.map((peer) => [peer.peerId, peer.softwareVersion]))
  return agents.map((agent) => ({ ...agent, softwareVersion: versionOf.get(agent.peerId) }))
}
