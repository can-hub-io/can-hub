import { useState } from 'react'
import { api, type BridgeGroup, type Interface, type MemberDirection } from '../api'
import { useAction, usePolling } from '../hooks'
import { busChoices, endpointOf, filtersOf, nameOf, textOf } from '../lib/bridges'
import { chosen } from '../lib/choice'
import { EditIds, IdsField } from './BridgeFields'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { Dialog, DialogContent, DialogFooter, DialogHeader, DialogTitle } from './ui/dialog'
import { ChoiceField, Field } from './ui/field'
import { FormDialog } from './ui/form-dialog'
import { Input } from './ui/input'
import { selectClass } from '../lib'
import { cn } from '../lib/utils'
import { DataTable, type Column } from './ui/data-table'
import { PollError } from './ui/poll-error'
import { RowMenu } from './ui/row-menu'
import { SectionHeader } from './ui/section-header'

const MEMBER_FILTERS_MAX = 8

const DIRECTION_LABELS: Record<MemberDirection, string> = {
  both: 'sends and receives',
  sends: 'only sends',
  receives: 'only receives',
}

const COLUMNS: Column<BridgeGroup>[] = [
  { header: 'Group', render: (group) => <span className="font-medium">{group.name}</span>, sort: (group) => group.name },
  { header: 'Members', render: (group) => <MemberBadges group={group} /> },
  { header: 'Ids', render: (group) => <span className="font-mono text-xs">{textOf(group.filters)}</span> },
  { header: 'Forwarded', render: (group) => group.forwarded.toLocaleString(), sort: (group) => group.forwarded, num: true },
  { header: 'Dropped', render: (group) => group.dropped.toLocaleString(), sort: (group) => group.dropped, num: true },
]

export function BridgeGroups({ interfaces }: { interfaces: Interface[] | null }) {
  const { data, error, updatedAt, refresh } = usePolling(api.bridgeGroups)
  const action = useAction(refresh)
  const [adding, setAdding] = useState(false)
  const [editingIds, setEditingIds] = useState<BridgeGroup | null>(null)
  const [editing, setEditing] = useState<string | null>(null)
  const edited = (data ?? []).find((group) => group.name === editing) ?? null

  return (
    <section className="space-y-4">
      <PollError error={error} updatedAt={updatedAt} />
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}
      <SectionHeader
        title="Groups"
        description="The buses of a group behave as one: a frame captured on any member is injected into every other member, never back into the one it came from. Clients also open a group as the interface group/<name> to read every member and write into all of them."
        addLabel="Add group"
        onAdd={() => setAdding(true)}
      />

      <DataTable
        rows={data}
        columns={COLUMNS}
        rowKey={(group) => group.name}
        actions={(group) => (
          <RowMenu
            label={`Actions for ${group.name}`}
            disabled={action.pending}
            actions={[
              { label: 'Members…', onSelect: () => setEditing(group.name) },
              { label: 'Edit ids…', onSelect: () => setEditingIds(group) },
              {
                label: 'Delete…',
                confirm: {
                  title: `Delete group ${group.name}?`,
                  description: `Its ${group.members.length} buses stop feeding each other.`,
                  confirmLabel: 'Delete',
                },
                onSelect: () => action.run(() => api.bridgeGroupDelete(group.name), 'Group deleted'),
              },
            ]}
          />
        )}
      />
      {adding && (
        <AddGroup
          groups={data}
          onSaved={refresh}
          onCreated={setEditing}
          onClose={() => setAdding(false)}
        />
      )}
      {editingIds && (
        <EditIds
          title={`Edit ids · ${editingIds.name}`}
          filters={editingIds.filters}
          save={(filters) => api.bridgeGroupSet(editingIds.name, filters)}
          onSaved={refresh}
          onClose={() => setEditingIds(null)}
        />
      )}
      {edited && (
        <MembersDialog group={edited} interfaces={interfaces} onChanged={refresh} onClose={() => setEditing(null)} />
      )}
    </section>
  )
}

function AddGroup({ groups, onSaved, onCreated, onClose }: {
  groups: BridgeGroup[] | null
  onSaved: () => void
  onCreated: (name: string) => void
  onClose: () => void
}) {
  const action = useAction(onSaved)
  const [name, setName] = useState('')
  const [ids, setIds] = useState('')

  const create = async () => {
    const group = name.trim()
    const filters = filtersOf(ids)
    if (!group) return action.setError('Name the group')
    if (groups?.some((existing) => existing.name === group)) return action.setError(`There is already a group called ${group}`)
    if (typeof filters === 'string') return action.setError(filters)
    if (!(await action.run(() => api.bridgeGroupSet(group, filters), `Group ${group} created`))) return
    onClose()
    onCreated(group)
  }

  return (
    <FormDialog title="Add group" submitLabel="Add group" pendingLabel="Adding…" pending={action.pending} error={action.error} onSubmit={create} onClose={onClose}>
      <Field label="Name" hint="You choose its buses in the next step.">
        {(id) => <Input id={id} autoFocus value={name} onChange={(e) => setName(e.target.value)} />}
      </Field>
      <IdsField value={ids} onChange={setIds} />
    </FormDialog>
  )
}

function MemberBadges({ group }: { group: BridgeGroup }) {
  if (group.members.length === 0) return <span className="text-gray-500">none yet</span>
  return (
    <div className="flex flex-wrap gap-1">
      {group.members.map((member) => (
        <Badge key={nameOf(member)} variant={member.online ? 'success' : 'warning'}>{nameOf(member)}</Badge>
      ))}
    </div>
  )
}

function MembersDialog({ group, interfaces, onChanged, onClose }: {
  group: BridgeGroup
  interfaces: Interface[] | null
  onChanged: () => void
  onClose: () => void
}) {
  const action = useAction(onChanged)
  const [member, setMember] = useState(chosen(''))
  const [direction, setDirection] = useState<MemberDirection>('both')
  const [ids, setIds] = useState('')

  const join = async (event: React.FormEvent) => {
    event.preventDefault()
    const endpoint = endpointOf(member.text)
    const filters = filtersOf(ids)
    if (!endpoint) return action.setError('Choose the bus, or type it as agent/interface')
    if (typeof filters === 'string') return action.setError(filters)
    if (filters.length > MEMBER_FILTERS_MAX) return action.setError(`A member takes at most ${MEMBER_FILTERS_MAX} ids`)
    if (await action.run(() => api.bridgeGroupJoin(group.name, endpoint, direction, filters), `${member.text} saved in ${group.name}`)) {
      setMember(chosen(''))
      setIds('')
    }
  }

  return (
    <Dialog open onOpenChange={(open) => !open && onClose()}>
      <DialogContent className="w-[calc(100%-2rem)] max-h-[calc(100vh-2rem)] max-w-lg overflow-y-auto">
        <DialogHeader>
          <DialogTitle>Members · {group.name}</DialogTitle>
        </DialogHeader>
        {action.error && <p className="text-sm text-red-600">{action.error}</p>}
        <ul className="divide-y divide-gray-100 rounded-md border border-gray-200">
          {group.members.map((m) => (
            <li key={nameOf(m)} className="flex items-center justify-between px-3 py-2 text-sm">
              <span className="flex flex-wrap items-center gap-2">
                {nameOf(m)}
                <Badge variant={m.online ? 'success' : 'warning'}>{m.online ? 'online' : 'offline'}</Badge>
                <Badge variant="secondary">{DIRECTION_LABELS[m.direction]}</Badge>
                <span className="font-mono text-xs text-gray-500">{textOf(m.filters)}</span>
              </span>
              <Button
                variant="outline"
                size="sm"
                disabled={action.pending}
                onClick={() => action.run(() => api.bridgeGroupLeave(group.name, m), `${nameOf(m)} left ${group.name}`)}
              >
                Remove
              </Button>
            </li>
          ))}
          {group.members.length === 0 && <li className="px-3 py-2 text-sm text-gray-500">No members yet.</li>}
        </ul>
        <form className="mt-4 space-y-4" onSubmit={join}>
          <ChoiceField
            label="Bus"
            choices={busChoices(interfaces)}
            value={member}
            onChange={setMember}
            otherLabel="Another bus…"
            otherPlaceholder="agent/interface"
          />
          <Field label="Direction">
            {(id) => (
              <select
                id={id}
                className={cn(selectClass, 'w-full')}
                value={direction}
                onChange={(e) => setDirection(e.target.value as MemberDirection)}
              >
                <option value="both">Sends and receives</option>
                <option value="sends">Only sends</option>
                <option value="receives">Only receives</option>
              </select>
            )}
          </Field>
          <IdsField label="CAN ids it sends" value={ids} onChange={setIds} />
          <Button type="submit" variant="outline" disabled={action.pending}>{action.pending ? 'Saving…' : 'Add or update'}</Button>
        </form>
        <p className="text-xs text-gray-500">Adding a member that is already in the group updates its direction and ids.</p>
        <DialogFooter>
          <Button type="button" variant="outline" onClick={onClose}>Done</Button>
        </DialogFooter>
      </DialogContent>
    </Dialog>
  )
}
