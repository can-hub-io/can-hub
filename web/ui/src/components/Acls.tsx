import { useState } from 'react'
import { api, type Acl, type AclLevel } from '../api'
import { useAction, usePolling } from '../hooks'
import { middleFp, selectClass, unknownObject } from '../lib'
import { Fingerprint } from './ui/fingerprint'
import { Badge } from './ui/badge'
import { Button } from './ui/button'
import { ConfirmButton } from './ui/confirm'
import { Input } from './ui/input'
import { DataTable, type Column } from './ui/data-table'
import { AgentOptions, InterfaceOptions, SubjectOptions } from './ui/acl-fields'
import { PollError } from './ui/poll-error'

const levelVariant: Record<string, 'secondary' | 'primary' | 'warning' | 'destructive'> = {
  none: 'secondary',
  r: 'primary',
  rw: 'warning',
  rwa: 'destructive',
}

const LEVEL_ORDER = ['none', 'r', 'rw', 'rwa']

const COLUMNS: Column<Acl>[] = [
  { header: 'Fingerprint', render: (a) => <Fingerprint value={a.fingerprintHex} full />, sort: (a) => a.fingerprintHex },
  { header: 'Object', render: (a) => `${a.agentName}/${a.interfaceName}`, sort: (a) => `${a.agentName}/${a.interfaceName}` },
  {
    header: 'Level',
    render: (a) => <Badge variant={levelVariant[a.level] ?? 'secondary'}>{a.level}</Badge>,
    sort: (a) => LEVEL_ORDER.indexOf(a.level),
  },
]

export function Acls() {
  const { data, error, updatedAt, refresh } = usePolling(api.acls)
  const interfaces = usePolling(api.interfaces)
  const peers = usePolling(api.peers)
  const action = useAction(refresh)
  const [fingerprint, setFingerprint] = useState('*')
  const [agent, setAgent] = useState('*')
  const [iface, setIface] = useState('*')
  const [level, setLevel] = useState<AclLevel>('r')

  const grant = (event: React.FormEvent) => {
    event.preventDefault()
    action.run(
      () => api.aclSet(fingerprint || '*', agent || '*', iface || '*', level),
      `Granted ${level} on ${agent || '*'}/${iface || '*'}`,
    )
  }

  return (
    <div className="space-y-4">
      <PollError error={error} updatedAt={updatedAt} />
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}
      <form className="flex flex-wrap items-center gap-2" onSubmit={grant}>
        <Input
          className="w-64"
          list="acl-subjects"
          placeholder="fingerprint or *"
          value={fingerprint}
          onChange={(e) => setFingerprint(e.target.value)}
        />
        <SubjectOptions id="acl-subjects" peers={peers.data} />
        <Input
          className="w-40"
          list="acl-agents"
          placeholder="agent or *"
          value={agent}
          onChange={(e) => setAgent(e.target.value)}
        />
        <AgentOptions id="acl-agents" interfaces={interfaces.data} />
        <Input
          className="w-40"
          list="acl-interfaces"
          placeholder="iface or *"
          value={iface}
          onChange={(e) => setIface(e.target.value)}
        />
        <InterfaceOptions id="acl-interfaces" interfaces={interfaces.data} agent={agent} />
        <select className={selectClass} value={level} onChange={(e) => setLevel(e.target.value as AclLevel)}>
          <option value="none">none</option>
          <option value="r">r</option>
          <option value="rw">rw</option>
          <option value="rwa">rwa</option>
        </select>
        <Button type="submit" disabled={action.pending}>{action.pending ? 'Granting…' : 'Grant'}</Button>
      </form>
      {unknownObject(interfaces.data, agent, iface) && (
        <p className="text-sm text-amber-700">
          No interface called {agent}/{iface} is connected right now. The grant still applies if one appears — check the
          spelling if you did not mean to pre-authorise it.
        </p>
      )}

      <DataTable
        rows={data}
        columns={COLUMNS}
        rowKey={(a) => `${a.fingerprintHex}-${a.agentName}-${a.interfaceName}`}
        searchLabel="Search fingerprint or bus"
        actions={(a) => (
          <ConfirmButton
            variant="outline"
            size="sm"
            disabled={action.pending}
            title="Revoke this grant?"
            description={`${middleFp(a.fingerprintHex)} on ${a.agentName}/${a.interfaceName}. Live sessions keep the access they opened with.`}
            confirmLabel="Revoke"
            destructive
            onConfirm={() => action.run(() => api.aclRevoke(a.fingerprintHex, a.agentName, a.interfaceName), 'Grant revoked')}
          >
            Revoke
          </ConfirmButton>
        )}
      />
    </div>
  )
}
