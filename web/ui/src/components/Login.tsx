import { useState } from 'react'
import { api, type AuthState } from '../api'
import { LoaderCircle } from 'lucide-react'
import { PASSWORD_MIN } from '../lib'
import { Logo } from './ui/Logo'
import { Button } from './ui/button'
import { Field } from './ui/field'
import { Input } from './ui/input'

export function Bootstrap({ onDone }: { onDone: () => void }) {
  return (
    <AuthForm
      title="Create the first admin"
      subtitle="Set up the initial administrator account"
      submitLabel="Create admin"
      pendingLabel="Creating…"
      confirmPassword
      action={(name, password) => api.setup(name, password)}
      onDone={onDone}
    />
  )
}

export function Login({ onDone }: { onDone: () => void }) {
  return (
    <AuthForm
      title="can-hub admin"
      subtitle="Sign in to the hub control panel"
      submitLabel="Sign in"
      pendingLabel="Signing in…"
      action={(name, password) => api.login(name, password)}
      onDone={onDone}
    />
  )
}

function AuthForm({ title, subtitle, submitLabel, pendingLabel, action, onDone, confirmPassword }: {
  title: string
  subtitle: string
  submitLabel: string
  pendingLabel: string
  action: (name: string, password: string) => Promise<AuthState>
  onDone: () => void
  confirmPassword?: boolean
}) {
  const [name, setName] = useState('')
  const [password, setPassword] = useState('')
  const [confirm, setConfirm] = useState('')
  const [error, setError] = useState<string | null>(null)
  const [pending, setPending] = useState(false)

  const submit = async (event: React.FormEvent) => {
    event.preventDefault()
    if (pending) return
    setError(null)
    if (confirmPassword) {
      if (password.length < PASSWORD_MIN) return setError(`The password needs at least ${PASSWORD_MIN} characters`)
      if (password !== confirm) return setError('The passwords do not match')
    }
    setPending(true)
    try {
      await action(name, password)
      onDone()
    } catch (cause) {
      setError(cause instanceof Error ? cause.message : String(cause))
      setPending(false)
    }
  }

  return (
    <div className="flex min-h-screen items-center justify-center px-4">
      <form onSubmit={submit} className="w-full max-w-sm rounded-xl border border-gray-200 bg-white p-8 shadow-sm">
        <div className="mb-6 flex flex-col items-center gap-2 text-center">
          <Logo size={44} />
          <h1 className="text-lg font-semibold text-gray-900">{title}</h1>
          <p className="text-sm text-gray-500">{subtitle}</p>
        </div>
        <div className="flex flex-col gap-4">
          {error && <p role="alert" className="rounded-md bg-red-50 px-3 py-2 text-sm text-red-700">{error}</p>}
          <Field label="User">
            {(id) => <Input id={id} autoComplete="username" value={name} onChange={(e) => setName(e.target.value)} autoFocus />}
          </Field>
          <Field label="Password" hint={confirmPassword && `At least ${PASSWORD_MIN} characters.`}>
            {(id) => (
              <Input
                id={id}
                type="password"
                autoComplete={confirmPassword ? 'new-password' : 'current-password'}
                value={password}
                onChange={(e) => setPassword(e.target.value)}
              />
            )}
          </Field>
          {confirmPassword && (
            <Field label="Confirm password">
              {(id) => <Input id={id} type="password" autoComplete="new-password" value={confirm} onChange={(e) => setConfirm(e.target.value)} />}
            </Field>
          )}
          <Button type="submit" className="mt-1 w-full" disabled={pending}>
            {pending && <LoaderCircle size={15} className="animate-spin" aria-hidden="true" />}
            {pending ? pendingLabel : submitLabel}
          </Button>
        </div>
      </form>
    </div>
  )
}
