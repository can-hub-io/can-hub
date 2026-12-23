import { useState } from 'react'
import { api, type Bridge, type Interface } from '../api'
import { busChoices, endpointOf, filtersOf, nameOf, textOf } from '../lib/bridges'
import { chosen } from '../lib/choice'
import { BridgeGroups } from './BridgeGroups'
import { useAction, usePolling } from '../hooks'
import { Badge } from './ui/badge'
import { EditIds, IdsField } from './BridgeFields'
import { DataTable, type Column } from './ui/data-table'
import { ChoiceField } from './ui/field'
import { FormDialog } from './ui/form-dialog'
import { PollError } from './ui/poll-error'
import { RowMenu } from './ui/row-menu'
import { SectionHeader } from './ui/section-header'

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
  const [adding, setAdding] = useState(false)
  const [editing, setEditing] = useState<Bridge | null>(null)

  return (
    <div className="space-y-8">
      <section className="space-y-4">
        <PollError error={error} updatedAt={updatedAt} />
        {action.error && <p className="text-sm text-red-600">{action.error}</p>}
        <SectionHeader
          title="Routes"
          description="Frames captured on the source bus are injected into the destination bus. Two routes in opposite directions join both buses; a bridged frame is never bridged again, so they do not loop. For telemetry, diagnostics and replication, not for control loops over the network."
          addLabel="Add route"
          onAdd={() => setAdding(true)}
        />

        <DataTable
          rows={data}
          columns={COLUMNS}
          rowKey={(bridge) => `${nameOf(bridge.source)}-${nameOf(bridge.destination)}`}
          searchLabel="Search bus or id"
          actions={(bridge) => (
            <RowMenu
              label={`Actions for ${nameOf(bridge.source)} to ${nameOf(bridge.destination)}`}
              disabled={action.pending}
              actions={[
                { label: 'Edit ids…', onSelect: () => setEditing(bridge) },
                {
                  label: 'Delete…',
                  confirm: {
                    title: 'Delete this route?',
                    description: `${nameOf(bridge.source)} stops feeding ${nameOf(bridge.destination)}.`,
                    confirmLabel: 'Delete',
                  },
                  onSelect: () => action.run(() => api.bridgeDelete(bridge.source, bridge.destination), 'Route deleted'),
                },
              ]}
            />
          )}
        />
      </section>
      {adding && (
        <AddRoute routes={data} interfaces={interfaces.data} onSaved={refresh} onClose={() => setAdding(false)} />
      )}
      {editing && (
        <EditIds
          title={`Edit ids · ${nameOf(editing.source)} to ${nameOf(editing.destination)}`}
          filters={editing.filters}
          save={(filters) => api.bridgeSet(editing.source, editing.destination, filters)}
          onSaved={refresh}
          onClose={() => setEditing(null)}
        />
      )}
      <BridgeGroups interfaces={interfaces.data} />
    </div>
  )
}

function AddRoute({ routes, interfaces, onSaved, onClose }: {
  routes: Bridge[] | null
  interfaces: Interface[] | null
  onSaved: () => void
  onClose: () => void
}) {
  const action = useAction(onSaved)
  const [source, setSource] = useState(chosen(''))
  const [destination, setDestination] = useState(chosen(''))
  const [ids, setIds] = useState('')
  const buses = busChoices(interfaces)

  const add = async () => {
    const from = endpointOf(source.text)
    const to = endpointOf(destination.text)
    const filters = filtersOf(ids)
    if (!from || !to) return action.setError('Choose both buses, or type them as agent/interface')
    if (nameOf(from) === nameOf(to)) return action.setError('The source and the destination are the same bus')
    if (typeof filters === 'string') return action.setError(filters)
    const exists = routes?.some((route) => nameOf(route.source) === nameOf(from) && nameOf(route.destination) === nameOf(to))
    if (exists) return action.setError('This route already exists. Use Edit ids on its row to change it.')
    if (await action.run(() => api.bridgeSet(from, to, filters), `Bridging ${nameOf(from)} into ${nameOf(to)}`)) onClose()
  }

  return (
    <FormDialog title="Add route" submitLabel="Add route" pendingLabel="Adding…" pending={action.pending} error={action.error} onSubmit={add} onClose={onClose}>
      <ChoiceField label="Source" choices={buses} value={source} onChange={setSource} otherLabel="Another bus…" otherPlaceholder="agent/interface" />
      <ChoiceField label="Destination" choices={buses} value={destination} onChange={setDestination} otherLabel="Another bus…" otherPlaceholder="agent/interface" />
      <IdsField value={ids} onChange={setIds} />
    </FormDialog>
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
