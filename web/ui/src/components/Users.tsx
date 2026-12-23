import { useMemo, useState } from 'react'
import { api, type ManagedGroup, type ManagedUser } from '../api'
import { useAction, usePolling } from '../hooks'
import { PASSWORD_MIN } from '../lib'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { ConfirmButton } from './ui/confirm'
import { Field } from './ui/field'
import { FormDialog } from './ui/form-dialog'
import { Input } from './ui/input'
import { SectionHeader } from './ui/section-header'
import { Dialog, DialogContent, DialogFooter, DialogHeader, DialogTitle } from './ui/dialog'
import { DataTable, type Column } from './ui/data-table'

const GROUP_COLUMNS: Column<ManagedGroup>[] = [
  { header: 'Group', render: (g) => <span className="font-medium text-gray-900">{g.name}</span>, sort: (g) => g.name },
  { header: 'Permissions', render: (g) => <PermissionBadges permissions={g.permissions} />, className: 'whitespace-normal' },
]

export function Users({ currentUser }: { currentUser: string | null }) {
  const users = usePolling(api.listManagedUsers)
  const groups = usePolling(api.listManagedGroups)
  const permissions = usePolling(api.listPermissions)
  const refreshAll = () => {
    users.refresh()
    groups.refresh()
  }
  const action = useAction(refreshAll)
  const [adding, setAdding] = useState<'user' | 'group' | null>(null)
  const [editingUser, setEditingUser] = useState<ManagedUser | null>(null)
  const [editingGroup, setEditingGroup] = useState<ManagedGroup | null>(null)

  const groupList = groups.data ?? []
  const permissionList = permissions.data ?? []
  const userColumns = useMemo(() => userColumnsFor(groups.data ?? [], currentUser), [groups.data, currentUser])

  return (
    <div className="space-y-8">
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}

      <section className="space-y-3">
        <SectionHeader
          title="Groups"
          description="A user has the permissions of every group they belong to."
          addLabel="Add group"
          onAdd={() => setAdding('group')}
        />
        <DataTable
          rows={groups.data}
          columns={GROUP_COLUMNS}
          rowKey={(g) => g.id}
          emptyText="No groups."
          actions={(g) => (
            <>
              <Button variant="outline" size="sm" onClick={() => setEditingGroup(g)}>Edit</Button>
              <ConfirmButton
                variant="outline"
                size="sm"
                disabled={action.pending}
                title={`Delete group ${g.name}?`}
                description="Members lose every permission this group granted them."
                confirmLabel="Delete"
                destructive
                onConfirm={() => action.run(() => api.deleteManagedGroup(g.id), `Group ${g.name} deleted`)}
              >
                Delete
              </ConfirmButton>
            </>
          )}
        />
      </section>

      <section className="space-y-3">
        <SectionHeader title="Users" addLabel="Add user" onAdd={() => setAdding('user')} />
        <DataTable
          rows={users.data}
          columns={userColumns}
          rowKey={(u) => u.id}
          searchLabel="Search user or group"
          emptyText="No users."
          actions={(u) => (
            <>
              <Button variant="outline" size="sm" onClick={() => setEditingUser(u)}>Edit</Button>
              {u.name !== currentUser && (
                <ConfirmButton
                  variant="outline"
                  size="sm"
                  disabled={action.pending}
                  title={`Delete user ${u.name}?`}
                  description="The account is removed and any open session for it stops working."
                  confirmLabel="Delete"
                  destructive
                  onConfirm={() => action.run(() => api.deleteManagedUser(u.id), `User ${u.name} deleted`)}
                >
                  Delete
                </ConfirmButton>
              )}
            </>
          )}
        />
      </section>

      {adding === 'group' && <AddGroup onSaved={refreshAll} onClose={() => setAdding(null)} />}
      {adding === 'user' && <AddUser onSaved={refreshAll} onClose={() => setAdding(null)} />}
      {editingGroup && (
        <EditGroup group={editingGroup} permissions={permissionList} onSaved={refreshAll} onClose={() => setEditingGroup(null)} />
      )}
      {editingUser && (
        <EditUser
          user={editingUser}
          groups={groupList}
          isSelf={editingUser.name === currentUser}
          onSaved={refreshAll}
          onClose={() => setEditingUser(null)}
        />
      )}
    </div>
  )
}

function AddGroup({ onSaved, onClose }: { onSaved: () => void; onClose: () => void }) {
  const action = useAction(onSaved)
  const [name, setName] = useState('')

  const add = async () => {
    const group = name.trim()
    if (!group) return action.setError('Enter the group name')
    if (await action.run(() => api.createManagedGroup(group), `Group ${group} created`)) onClose()
  }

  return (
    <FormDialog title="Add group" submitLabel="Add group" pendingLabel="Adding…" pending={action.pending} error={action.error} onSubmit={add} onClose={onClose}>
      <Field label="Name" hint="It starts without permissions: use Edit on its row to give it some.">
        {(id) => <Input id={id} autoFocus value={name} onChange={(e) => setName(e.target.value)} />}
      </Field>
    </FormDialog>
  )
}

function AddUser({ onSaved, onClose }: { onSaved: () => void; onClose: () => void }) {
  const action = useAction(onSaved)
  const [name, setName] = useState('')
  const [password, setPassword] = useState('')

  const add = async () => {
    const user = name.trim()
    if (!user) return action.setError('Enter the user name')
    if (password.length < PASSWORD_MIN) return action.setError(`The password needs at least ${PASSWORD_MIN} characters`)
    if (await action.run(() => api.createManagedUser(user, password), `User ${user} created`)) onClose()
  }

  return (
    <FormDialog title="Add user" submitLabel="Add user" pendingLabel="Adding…" pending={action.pending} error={action.error} onSubmit={add} onClose={onClose}>
      <Field label="User name" hint="It starts in no group: use Edit on its row to add it to one.">
        {(id) => <Input id={id} autoFocus autoComplete="off" value={name} onChange={(e) => setName(e.target.value)} />}
      </Field>
      <Field label="Password" hint={`At least ${PASSWORD_MIN} characters.`}>
        {(id) => <Input id={id} type="password" autoComplete="new-password" value={password} onChange={(e) => setPassword(e.target.value)} />}
      </Field>
    </FormDialog>
  )
}

function userColumnsFor(groups: ManagedGroup[], currentUser: string | null): Column<ManagedUser>[] {
  const nameById = new Map(groups.map((group) => [group.id, group.name]))
  const groupsOf = (user: ManagedUser) => user.groupIds.map((id) => nameById.get(id) ?? `#${id}`).join(', ')
  return [
    {
      header: 'User',
      render: (u) => (
        <span className="font-medium text-gray-900">
          {u.name}
          {u.name === currentUser && <span className="ml-2 text-xs font-normal text-gray-400">(you)</span>}
        </span>
      ),
      sort: (u) => u.name,
    },
    {
      header: 'Status',
      render: (u) => (u.enabled ? <Badge variant="success">enabled</Badge> : <Badge variant="secondary">disabled</Badge>),
      sort: (u) => (u.enabled ? 'enabled' : 'disabled'),
    },
    { header: 'Groups', render: (u) => groupsOf(u) || <span className="text-gray-400">none</span>, sort: groupsOf },
  ]
}

function PermissionBadges({ permissions }: { permissions: string[] }) {
  if (permissions.length === 0) return <span className="text-gray-400">none</span>
  return (
    <div className="flex flex-wrap gap-1">
      {permissions.map((p) => <Badge key={p} variant="secondary" className="font-mono">{p}</Badge>)}
    </div>
  )
}

function EditGroup({ group, permissions, onSaved, onClose }: {
  group: ManagedGroup
  permissions: string[]
  onSaved: () => void
  onClose: () => void
}) {
  const action = useAction(onSaved)
  const [selected, setSelected] = useState<string[]>(group.permissions)
  const toggle = (p: string) => setSelected((s) => (s.includes(p) ? s.filter((x) => x !== p) : [...s, p]))
  const save = async () => {
    if (await action.run(() => api.setGroupPermissions(group.id, selected), `Group ${group.name} saved`)) onClose()
  }
  return (
    <Dialog open onOpenChange={(open) => !open && onClose()}>
      <DialogContent>
        <DialogHeader><DialogTitle>Edit group · {group.name}</DialogTitle></DialogHeader>
        {action.error && <p className="text-sm text-red-600">{action.error}</p>}
        <div className="space-y-2">
          {permissions.map((p) => (
            <label key={p} className="flex items-center gap-2 text-sm">
              <input type="checkbox" className="accent-primary-600" checked={selected.includes(p)} onChange={() => toggle(p)} />
              <code className="rounded bg-gray-100 px-1.5 py-0.5 text-xs">{p}</code>
            </label>
          ))}
        </div>
        <DialogFooter>
          <Button variant="outline" onClick={onClose}>Cancel</Button>
          <Button disabled={action.pending} onClick={save}>{action.pending ? 'Saving…' : 'Save'}</Button>
        </DialogFooter>
      </DialogContent>
    </Dialog>
  )
}

function ResetPassword({ user, error, pending, onCancel, onSubmit }: {
  user: ManagedUser
  error: string | null
  pending: boolean
  onCancel: () => void
  onSubmit: (password: string) => void
}) {
  const [password, setPassword] = useState('')
  const [confirmation, setConfirmation] = useState('')
  const tooShort = password.length > 0 && password.length < PASSWORD_MIN
  const mismatch = confirmation.length > 0 && confirmation !== password
  const valid = password.length >= PASSWORD_MIN && confirmation === password

  const submit = (event: React.FormEvent) => {
    event.preventDefault()
    if (valid) onSubmit(password)
  }

  return (
    <Dialog open onOpenChange={(open) => !open && onCancel()}>
      <DialogContent>
        <DialogHeader><DialogTitle>Reset password · {user.name}</DialogTitle></DialogHeader>
        {error && <p className="text-sm text-red-600">{error}</p>}
        <form className="space-y-3" onSubmit={submit}>
          <div className="space-y-1">
            <label className="text-sm font-medium text-gray-800" htmlFor="reset-password">New password</label>
            <Input
              id="reset-password"
              type="password"
              autoComplete="new-password"
              value={password}
              onChange={(e) => setPassword(e.target.value)}
            />
            {tooShort && <p className="text-xs text-red-600">At least {PASSWORD_MIN} characters.</p>}
          </div>
          <div className="space-y-1">
            <label className="text-sm font-medium text-gray-800" htmlFor="reset-confirm">Confirm password</label>
            <Input
              id="reset-confirm"
              type="password"
              autoComplete="new-password"
              value={confirmation}
              onChange={(e) => setConfirmation(e.target.value)}
            />
            {mismatch && <p className="text-xs text-red-600">The two entries do not match.</p>}
          </div>
          <DialogFooter>
            <Button type="button" variant="outline" onClick={onCancel}>Cancel</Button>
            <Button type="submit" disabled={!valid || pending}>Reset password</Button>
          </DialogFooter>
        </form>
      </DialogContent>
    </Dialog>
  )
}

function EditUser({ user, groups, isSelf, onSaved, onClose }: {
  user: ManagedUser
  groups: ManagedGroup[]
  isSelf: boolean
  onSaved: () => void
  onClose: () => void
}) {
  const action = useAction(onSaved)
  const [enabled, setEnabled] = useState(user.enabled)
  const [memberOf, setMemberOf] = useState<number[]>(user.groupIds)
  const [resetting, setResetting] = useState(false)
  const toggle = (id: number) => setMemberOf((s) => (s.includes(id) ? s.filter((x) => x !== id) : [...s, id]))

  const save = async () => {
    if (await action.run(() => api.updateManagedUser(user.id, enabled, memberOf), `User ${user.name} saved`)) onClose()
  }

  const resetPassword = async (password: string) => {
    if (await action.run(() => api.resetUserPassword(user.id, password), `Password reset for ${user.name}`)) setResetting(false)
  }

  return (
    <Dialog open onOpenChange={(open) => !open && onClose()}>
      <DialogContent>
        <DialogHeader><DialogTitle>Edit user · {user.name}</DialogTitle></DialogHeader>
        {action.error && <p className="text-sm text-red-600">{action.error}</p>}
        <label className="flex items-center gap-2 text-sm font-medium text-gray-800">
          <input
            type="checkbox"
            className="accent-primary-600 disabled:opacity-50"
            checked={enabled}
            disabled={isSelf}
            onChange={(e) => setEnabled(e.target.checked)}
          />
          Enabled{isSelf && <span className="text-xs font-normal text-gray-400">(can't disable yourself)</span>}
        </label>
        <div className="mt-4 text-xs font-semibold uppercase tracking-wide text-gray-400">Groups</div>
        <div className="mt-2 space-y-2">
          {groups.map((g) => (
            <label key={g.id} className="flex items-center gap-2 text-sm">
              <input type="checkbox" className="accent-primary-600" checked={memberOf.includes(g.id)} onChange={() => toggle(g.id)} />
              {g.name}
            </label>
          ))}
          {groups.length === 0 && <span className="text-sm text-gray-400">No groups yet.</span>}
        </div>
        <DialogFooter className="justify-between">
          <Button variant="outline" onClick={() => setResetting(true)}>Reset password</Button>
          <div className="flex gap-2">
            <Button variant="outline" onClick={onClose}>Cancel</Button>
            <Button disabled={action.pending} onClick={save}>{action.pending ? 'Saving…' : 'Save'}</Button>
          </div>
        </DialogFooter>
      </DialogContent>
      {resetting && (
        <ResetPassword user={user} error={action.error} pending={action.pending} onCancel={() => setResetting(false)} onSubmit={resetPassword} />
      )}
    </Dialog>
  )
}
