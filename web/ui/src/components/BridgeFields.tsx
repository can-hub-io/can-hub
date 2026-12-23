import { useState } from 'react'
import { type CanFilter } from '../api'
import { useAction } from '../hooks'
import { filtersOf, textOf } from '../lib/bridges'
import { Field } from './ui/field'
import { FormDialog } from './ui/form-dialog'
import { Input } from './ui/input'

export function IdsField({ label = 'CAN ids', value, onChange }: {
  label?: string
  value: string
  onChange: (ids: string) => void
}) {
  return (
    <Field label={label} hint="In hex, as id or id:mask. Leave it empty for every id.">
      {(id) => <Input id={id} placeholder="100 200:700" value={value} onChange={(e) => onChange(e.target.value)} />}
    </Field>
  )
}

export function EditIds({ title, filters, save, onSaved, onClose }: {
  title: string
  filters: CanFilter[]
  save: (filters: CanFilter[]) => Promise<void>
  onSaved: () => void
  onClose: () => void
}) {
  const action = useAction(onSaved)
  const [ids, setIds] = useState(filters.length === 0 ? '' : textOf(filters))

  const submit = async () => {
    const parsed = filtersOf(ids)
    if (typeof parsed === 'string') return action.setError(parsed)
    if (await action.run(() => save(parsed), 'Ids saved')) onClose()
  }

  return (
    <FormDialog title={title} submitLabel="Save" pendingLabel="Saving…" pending={action.pending} error={action.error} onSubmit={submit} onClose={onClose}>
      <IdsField value={ids} onChange={setIds} />
    </FormDialog>
  )
}
