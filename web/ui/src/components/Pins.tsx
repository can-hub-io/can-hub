import { useState } from 'react'
import { api, type Pin } from '../api'
import { useAction, usePolling } from '../hooks'
import { fingerprintError, normalizeFingerprint } from '../lib/fingerprint'
import { Fingerprint } from './ui/fingerprint'
import { ConfirmButton } from './ui/confirm'
import { Field } from './ui/field'
import { FormDialog } from './ui/form-dialog'
import { Input } from './ui/input'
import { SectionHeader } from './ui/section-header'
import { DataTable, type Column } from './ui/data-table'
import { PollError } from './ui/poll-error'

const COLUMNS: Column<Pin>[] = [
  { header: 'Agent', render: (p) => <span className="font-medium text-gray-900">{p.agentName}</span>, sort: (p) => p.agentName },
  { header: 'Fingerprint', render: (p) => <Fingerprint value={p.fingerprintHex} full />, sort: (p) => p.fingerprintHex },
]

export function Pins() {
  const { data, error, updatedAt, refresh } = usePolling(api.pins)
  const action = useAction(refresh)
  const [adding, setAdding] = useState(false)

  return (
    <div className="space-y-4">
      <PollError error={error} updatedAt={updatedAt} />
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}
      <SectionHeader
        description="Only the pinned fingerprint can use an agent name. For an agent that is already connected, use the Pin button on its Agents row."
        addLabel="Add pin"
        onAdd={() => setAdding(true)}
      />

      <DataTable
        rows={data}
        columns={COLUMNS}
        rowKey={(p) => p.agentName}
        searchLabel="Search agent or fingerprint"
        actions={(p) => (
          <ConfirmButton
            variant="outline"
            size="sm"
            disabled={action.pending}
            title={`Delete pin for ${p.agentName}?`}
            description="The agent will be able to pin a new fingerprint on its next connection."
            confirmLabel="Delete"
            destructive
            onConfirm={() => action.run(() => api.pinDelete(p.agentName), `Pin for ${p.agentName} deleted`)}
          >
            Delete
          </ConfirmButton>
        )}
      />
      {adding && <AddPin onSaved={refresh} onClose={() => setAdding(false)} />}
    </div>
  )
}

function AddPin({ onSaved, onClose }: { onSaved: () => void; onClose: () => void }) {
  const action = useAction(onSaved)
  const [name, setName] = useState('')
  const [fingerprint, setFingerprint] = useState('')

  const add = async () => {
    const agent = name.trim()
    const normalized = normalizeFingerprint(fingerprint)
    if (!agent) return action.setError('Enter the agent name')
    const invalid = fingerprintError(normalized)
    if (invalid) return action.setError(invalid)
    if (await action.run(() => api.pinAdd(agent, normalized), `Pinned ${agent}`)) onClose()
  }

  return (
    <FormDialog title="Add pin" submitLabel="Add pin" pendingLabel="Adding…" pending={action.pending} error={action.error} onSubmit={add} onClose={onClose}>
      <Field label="Agent name">
        {(id) => <Input id={id} autoFocus value={name} onChange={(e) => setName(e.target.value)} />}
      </Field>
      <Field label="Fingerprint" hint="Run can-hub-agent --show-identity on the device to print it.">
        {(id) => <Input id={id} className="font-mono text-xs" value={fingerprint} onChange={(e) => setFingerprint(e.target.value)} />}
      </Field>
    </FormDialog>
  )
}
