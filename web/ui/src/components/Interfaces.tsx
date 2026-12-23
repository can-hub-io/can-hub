import { useState } from 'react'
import { api, PERMISSION, type Interface } from '../api'
import { usePolling } from '../hooks'
import { can } from '../lib'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { ConfigureDialog } from './ConfigureDialog'
import { DataTable, type Column } from './ui/data-table'
import { GrantDialog } from './GrantDialog'
import { PollError } from './ui/poll-error'

// A bridge group is listed as group/<name>; the hub serves it, nothing to configure.
const GROUP_AGENT = 'group'

const MODE_LABELS: Record<Interface['mode'], string> = { unknown: '', classic: 'classic', fd: 'CAN FD' }

const COLUMNS: Column<Interface>[] = [
  {
    header: 'Interface',
    render: (i) => <span className="font-mono text-gray-800">{i.agentName}/{i.interfaceName}</span>,
    sort: (i) => `${i.agentName}/${i.interfaceName}`,
  },
  {
    header: 'Mode',
    render: (i) => (MODE_LABELS[i.mode] ? <Badge variant="secondary">{MODE_LABELS[i.mode]}</Badge> : <span className="text-gray-400">—</span>),
    sort: (i) => MODE_LABELS[i.mode],
  },
  { header: 'Subscribers', render: (i) => i.subscriberCount, sort: (i) => i.subscriberCount, num: true },
  { header: 'Frames', render: (i) => i.framesReceived.toLocaleString(), sort: (i) => i.framesReceived, num: true },
  { header: 'TX dropped', render: (i) => i.txDropped.toLocaleString(), sort: (i) => i.txDropped, num: true },
]

export function Interfaces({ permissions }: { permissions: string[] }) {
  const { data, error, updatedAt } = usePolling(api.interfaces)
  const allowConfig = can(permissions, PERMISSION.interfacesConfig)
  const allowAcl = can(permissions, PERMISSION.aclManage)
  const [granting, setGranting] = useState<Interface | null>(null)
  const [configuring, setConfiguring] = useState<Interface | null>(null)

  return (
    <div className="space-y-4">
      <PollError error={error} updatedAt={updatedAt} />
      <DataTable
        rows={data}
        columns={COLUMNS}
        rowKey={(i) => i.interfaceId}
        searchLabel="Search agent or interface"
        actions={!allowConfig && !allowAcl ? undefined : (i) => (
          <>
            {allowConfig && i.agentName !== GROUP_AGENT && (
              <Button variant="outline" size="sm" onClick={() => setConfiguring(i)}>Configure…</Button>
            )}
            {allowAcl && <Button variant="outline" size="sm" onClick={() => setGranting(i)}>Grant</Button>}
          </>
        )}
      />

      {configuring && (
        <ConfigureDialog
          agentName={configuring.agentName}
          interfaceName={configuring.interfaceName}
          onClose={() => setConfiguring(null)}
        />
      )}
      {granting && (
        <GrantDialog
          agentName={granting.agentName}
          interfaceName={granting.interfaceName}
          onClose={() => setGranting(null)}
        />
      )}
    </div>
  )
}
