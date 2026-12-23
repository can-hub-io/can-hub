import { useState } from 'react'
import { api } from '../api'
import { useAction } from '../hooks'
import { PASSWORD_MIN } from '../lib'
import { Field } from './ui/field'
import { FormDialog } from './ui/form-dialog'
import { Input } from './ui/input'

export function ChangePassword({ onClose }: { onClose: () => void }) {
  const action = useAction(onClose)
  const [current, setCurrent] = useState('')
  const [next, setNext] = useState('')
  const [confirm, setConfirm] = useState('')

  const submit = () => {
    if (next.length < PASSWORD_MIN) return action.setError(`The new password needs at least ${PASSWORD_MIN} characters`)
    if (next !== confirm) return action.setError('The new passwords do not match')
    action.run(() => api.changeOwnPassword(current, next), 'Password changed. Other sessions were signed out.')
  }

  return (
    <FormDialog
      title="Change password"
      submitLabel="Change password"
      pendingLabel="Saving…"
      pending={action.pending}
      error={action.error}
      onSubmit={submit}
      onClose={onClose}
    >
      <Field label="Current password">
        {(id) => <Input id={id} type="password" autoComplete="current-password" autoFocus value={current} onChange={(e) => setCurrent(e.target.value)} />}
      </Field>
      <Field label="New password" hint={`At least ${PASSWORD_MIN} characters.`}>
        {(id) => <Input id={id} type="password" autoComplete="new-password" value={next} onChange={(e) => setNext(e.target.value)} />}
      </Field>
      <Field label="Confirm new password">
        {(id) => <Input id={id} type="password" autoComplete="new-password" value={confirm} onChange={(e) => setConfirm(e.target.value)} />}
      </Field>
    </FormDialog>
  )
}
