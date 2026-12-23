import { useState } from 'react'
import { api, type Bridge, type Interface } from '../api'
import { endpointOf, filtersOf, nameOf, textOf } from '../lib/bridges'
import { BridgeGroups } from './BridgeGroups'
import { useAction, usePolling } from '../hooks'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { ConfirmButton } from './ui/confirm'
import { Input } from './ui/input'
import { DataTable, type Column } from './ui/data-table'
import { PollError } from './ui/poll-error'

const COLUMNS: Column<Bridge>[] = [
  { header: 'Source', render: (bridge) => nameOf(bridge.source), sort: (bridge) => nameOf(bridge.source) },
  { header: 'Destination', render: (bridge) => nameOf(bridge.destination), sort: (bridge) => nameOf(bridge.destination) },
  { header: 'Ids', render: (bridge) => <span className="font-mono text-xs">{textOf(bridge.filters)}</span>, search: (bridge) => textOf(bridge.filters) },
  { header: 'State', render: (bridge) => <StateBadge bridge={bridge} />, sort: stateOf },
  { header: 'Forwarded', render: (bridge) => bridge.forwarded.toLocaleString(), sort: (bridge) => bridge.forwarded, num: true },
  { header: 'Dropped', render: (bridge) => bridge.dropped.toLocaleString(), sort: (bridge) => bridge.dropped, num: true },
]

export function Bridges() {
  const { data, error, updatedAt, refresh } = usePolling(api.bridges)
  const interfaces = usePolling(api.interfaces)
  const action = useAction(refresh)
  const [source, setSource] = useState('')
  const [destination, setDestination] = useState('')
  const [ids, setIds] = useState('')

  const add = (event: React.FormEvent) => {
    event.preventDefault()
    const from = endpointOf(source)
    const to = endpointOf(destination)
    const filters = filtersOf(ids)
    if (!from || !to) return action.setError('Name both buses as agent/interface')
    if (typeof filters === 'string') return action.setError(filters)
    action.run(() => api.bridgeSet(from, to, filters), `Bridging ${source} into ${destination}`)
  }

  return (
    <div className="space-y-8">
      <section className="space-y-4">
        <h2 className="text-base font-semibold text-gray-900">Routes</h2>
        <PollError error={error} updatedAt={updatedAt} />
        {action.error && <p className="text-sm text-red-600">{action.error}</p>}
        <p className="text-sm text-gray-600">
          Frames captured on the source bus are injected into the destination bus. Two routes in opposite directions join
          both buses; a bridged frame is never bridged again, so they do not loop. For telemetry, diagnostics and
          replication, not for control loops over the network.
        </p>
        <form className="flex flex-wrap items-center gap-2" onSubmit={add}>
          <Input
            className="w-48"
            list="bridge-interfaces"
            placeholder="source agent/iface"
            value={source}
            onChange={(e) => setSource(e.target.value)}
          />
          <span className="text-gray-500">→</span>
          <Input
            className="w-48"
            list="bridge-interfaces"
            placeholder="destination agent/iface"
            value={destination}
            onChange={(e) => setDestination(e.target.value)}
          />
          <Input
            className="w-64"
            placeholder="hex ids: 100 200:700 (empty = all)"
            value={ids}
            onChange={(e) => setIds(e.target.value)}
          />
          <InterfaceNames id="bridge-interfaces" interfaces={interfaces.data} />
          <Button type="submit" disabled={action.pending}>{action.pending ? 'Adding…' : 'Add route'}</Button>
        </form>

        <DataTable
          rows={data}
          columns={COLUMNS}
          rowKey={(bridge) => `${nameOf(bridge.source)}-${nameOf(bridge.destination)}`}
          searchLabel="Search bus or id"
          actions={(bridge) => (
            <ConfirmButton
              variant="outline"
              size="sm"
              disabled={action.pending}
              title="Delete this route?"
              description={`${nameOf(bridge.source)} stops feeding ${nameOf(bridge.destination)}.`}
              confirmLabel="Delete"
              destructive
              onConfirm={() => action.run(() => api.bridgeDelete(bridge.source, bridge.destination), 'Route deleted')}
            >
              Delete
            </ConfirmButton>
          )}
        />
      </section>
      <BridgeGroups interfaces={interfaces.data} />
    </div>
  )
}

function StateBadge({ bridge }: { bridge: Bridge }) {
  const state = stateOf(bridge)
  return <Badge variant={state === 'active' ? 'success' : 'warning'}>{state}</Badge>
}

function stateOf(bridge: Bridge): string {
  if (bridge.sourceOnline && bridge.destinationOnline) return 'active'
  if (!bridge.sourceOnline && !bridge.destinationOnline) return 'both ends offline'
  return `waiting for ${bridge.sourceOnline ? 'destination' : 'source'}`
}

export function InterfaceNames({ id, interfaces }: { id: string; interfaces: Interface[] | null }) {
  return (
    <datalist id={id}>
      {(interfaces ?? []).map((i) => (
        <option key={`${i.agentName}/${i.interfaceName}`} value={`${i.agentName}/${i.interfaceName}`} />
      ))}
    </datalist>
  )
}
