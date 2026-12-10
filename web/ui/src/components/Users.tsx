import { useState } from 'react'
import { api, type ManagedGroup, type ManagedUser } from '../api'
import { useAction, usePolling } from '../hooks'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { ConfirmButton } from './ui/confirm'
import { Input } from './ui/input'
import { Dialog, DialogContent, DialogFooter, DialogHeader, DialogTitle } from './ui/dialog'
import { Table, Tbody, Td, Th, Thead, Tr } from './ui/table'

const PASSWORD_MIN = 8

export function Users({ currentUser }: { currentUser: string | null }) {
  const users = usePolling(api.listManagedUsers)
  const groups = usePolling(api.listManagedGroups)
  const permissions = usePolling(api.listPermissions)
  const refreshAll = () => {
    users.refresh()
    groups.refresh()
  }
  const action = useAction(refreshAll)
  const [userName, setUserName] = useState('')
  const [userPassword, setUserPassword] = useState('')
  const [groupName, setGroupName] = useState('')
  const [editingUser, setEditingUser] = useState<ManagedUser | null>(null)
  const [editingGroup, setEditingGroup] = useState<ManagedGroup | null>(null)

  const groupList = groups.data ?? []
  const permissionList = permissions.data ?? []
  const groupNameOf = (id: number) => groupList.find((g) => g.id === id)?.name ?? `#${id}`

  const addUser = (event: React.FormEvent) => {
    event.preventDefault()
    if (!userName || !userPassword) return action.setError('name and password required')
    action.run(async () => {
      await api.createManagedUser(userName, userPassword)
      setUserName('')
      setUserPassword('')
    }, `User ${userName} created`)
  }

  const addGroup = (event: React.FormEvent) => {
    event.preventDefault()
    if (!groupName) return action.setError('group name required')
    action.run(async () => {
      await api.createManagedGroup(groupName)
      setGroupName('')
    }, `Group ${groupName} created`)
  }

  return (
    <div className="space-y-8">
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}

      <section className="space-y-3">
        <h2 className="text-base font-semibold text-gray-900">Groups</h2>
        <form className="flex flex-wrap items-center gap-2" onSubmit={addGroup}>
          <Input className="w-56" placeholder="group name" value={groupName} onChange={(e) => setGroupName(e.target.value)} />
          <Button type="submit" disabled={action.pending}>{action.pending ? 'Adding…' : 'Add group'}</Button>
        </form>
        <Table>
          <Thead>
            <Tr className="hover:bg-transparent"><Th>Group</Th><Th>Permissions</Th><Th></Th></Tr>
          </Thead>
          <Tbody>
            {groupList.map((g) => (
              <Tr key={g.id}>
                <Td className="font-medium text-gray-900">{g.name}</Td>
                <Td>
                  {g.permissions.length ? (
                    <div className="flex flex-wrap gap-1">
                      {g.permissions.map((p) => <Badge key={p} variant="secondary" className="font-mono">{p}</Badge>)}
                    </div>
                  ) : (
                    <span className="text-gray-400">none</span>
                  )}
                </Td>
                <Td>
                  <div className="flex justify-end gap-2">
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
                  </div>
                </Td>
              </Tr>
            ))}
            {groupList.length === 0 && (
              <Tr className="hover:bg-transparent"><Td className="text-gray-500" colSpan={3}>No groups.</Td></Tr>
            )}
          </Tbody>
        </Table>
      </section>

      <section className="space-y-3">
        <h2 className="text-base font-semibold text-gray-900">Users</h2>
        <form className="flex flex-wrap items-center gap-2" onSubmit={addUser}>
          <Input className="w-56" placeholder="user name" value={userName} onChange={(e) => setUserName(e.target.value)} />
          <Input
            className="w-56"
            placeholder="password"
            type="password"
            autoComplete="new-password"
            value={userPassword}
            onChange={(e) => setUserPassword(e.target.value)}
          />
          <Button type="submit" disabled={action.pending}>{action.pending ? 'Adding…' : 'Add user'}</Button>
        </form>
        <Table>
          <Thead>
            <Tr className="hover:bg-transparent"><Th>User</Th><Th>Status</Th><Th>Groups</Th><Th></Th></Tr>
          </Thead>
          <Tbody>
            {(users.data ?? []).map((u) => {
              const isSelf = u.name === currentUser
              return (
                <Tr key={u.id}>
                  <Td className="font-medium text-gray-900">
                    {u.name}
                    {isSelf && <span className="ml-2 text-xs font-normal text-gray-400">(you)</span>}
                  </Td>
                  <Td>
                    {u.enabled ? <Badge variant="success">enabled</Badge> : <Badge variant="secondary">disabled</Badge>}
                  </Td>
                  <Td className="text-gray-600">
                    {u.groupIds.length ? u.groupIds.map(groupNameOf).join(', ') : <span className="text-gray-400">none</span>}
                  </Td>
                  <Td>
                    <div className="flex justify-end gap-2">
                      <Button variant="outline" size="sm" onClick={() => setEditingUser(u)}>Edit</Button>
                      {!isSelf && (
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
                    </div>
                  </Td>
                </Tr>
              )
            })}
            {(users.data ?? []).length === 0 && (
              <Tr className="hover:bg-transparent"><Td className="text-gray-500" colSpan={4}>No users.</Td></Tr>
            )}
          </Tbody>
        </Table>
      </section>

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
