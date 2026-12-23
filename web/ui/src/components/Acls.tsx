import { useMemo, useState } from 'react'
import { api, type Acl } from '../api'
import { useAction, usePolling } from '../hooks'
import { middleFp } from '../lib'
import { ANY, clientNames, levelRank, LEVELS, objectText } from '../lib/acl'
import { GrantDialog } from './GrantDialog'
import { Badge } from './ui/badge'
import { ConfirmButton } from './ui/confirm'
import { DataTable, type Column } from './ui/data-table'
import { Fingerprint } from './ui/fingerprint'
import { PollError } from './ui/poll-error'
import { SectionHeader } from './ui/section-header'

export function Acls() {
  const { data, error, updatedAt, refresh } = usePolling(api.acls)
  const peers = usePolling(api.peers)
  const action = useAction(refresh)
  const [adding, setAdding] = useState(false)
  const columns = useMemo(() => columnsFor(clientNames(peers.data)), [peers.data])

  return (
    <div className="space-y-4">
      <PollError error={error} updatedAt={updatedAt} />
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}
      <SectionHeader
        description="A client that matches no rule can read every bus and send to none. When several rules match, the most specific one wins."
        addLabel="Add rule"
        onAdd={() => setAdding(true)}
      />
      <DataTable
        rows={data}
        columns={columns}
        rowKey={(a) => `${a.fingerprintHex}-${a.agentName}-${a.interfaceName}`}
        searchLabel="Search client, fingerprint or bus"
        actions={(a) => (
          <ConfirmButton
            variant="outline"
            size="sm"
            disabled={action.pending}
            title="Revoke this rule?"
            description={`${middleFp(a.fingerprintHex)} on ${a.agentName}/${a.interfaceName}. Live sessions keep the access they opened with.`}
            confirmLabel="Revoke"
            destructive
            onConfirm={() => action.run(() => api.aclRevoke(a.fingerprintHex, a.agentName, a.interfaceName), 'Rule revoked')}
          >
            Revoke
          </ConfirmButton>
        )}
      />
      {adding && <GrantDialog rules={data} onSaved={refresh} onClose={() => setAdding(false)} />}
    </div>
  )
}

function columnsFor(names: Map<string, string>): Column<Acl>[] {
  const nameOf = (rule: Acl) => {
    if (rule.fingerprintHex === ANY) return 'Any client'
    return names.get(rule.fingerprintHex) ?? 'Not connected'
  }
  return [
    {
      header: 'Client',
      render: (a) => <Subject rule={a} name={nameOf(a)} />,
      sort: nameOf,
      search: (a) => a.fingerprintHex,
    },
    {
      header: 'Applies to',
      render: (a) => objectText(a.agentName, a.interfaceName),
      sort: (a) => objectText(a.agentName, a.interfaceName),
      search: (a) => `${a.agentName}/${a.interfaceName}`,
    },
    { header: 'Level', render: (a) => <Level level={a.level} />, sort: (a) => levelRank(a.level), search: (a) => `${a.level} ${labelOf(a.level)}` },
  ]
}

function Subject({ rule, name }: { rule: Acl; name: string }) {
  return (
    <div>
      <div className="font-medium text-gray-900">{name || 'Unnamed client'}</div>
      {rule.fingerprintHex === ANY
        ? <div className="text-xs text-gray-600">without a rule of its own</div>
        : <Fingerprint value={rule.fingerprintHex} />}
    </div>
  )
}

function Level({ level }: { level: string }) {
  const info = LEVELS.find((candidate) => candidate.value === level)
  if (!info) return <Badge variant="secondary">{level}</Badge>
  return (
    <div className="space-y-1">
      <Badge variant={info.variant}>{info.label}</Badge>
      <div className="text-xs text-gray-600">{info.description}</div>
    </div>
  )
}

const labelOf = (level: string) => LEVELS.find((info) => info.value === level)?.label ?? ''
