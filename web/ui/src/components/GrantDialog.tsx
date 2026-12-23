import { useState } from 'react'
import { api, type Acl, type AclLevel, type Interface, type Peer } from '../api'
import { useAction, usePolling } from '../hooks'
import { middleFp, unknownObject } from '../lib'
import { ANY, clientNames, LEVELS, objectText } from '../lib/acl'
import { chosen, sameLabel, type Choice } from '../lib/choice'
import { fingerprintError, normalizeFingerprint } from '../lib/fingerprint'
import { cn } from '../lib/utils'
import { ChoiceField } from './ui/field'
import { FormDialog } from './ui/form-dialog'

// Without an agent and interface the dialog asks for them too: a rule written
// from the ACLs tab, or for a client the hub turned away.
export function GrantDialog({ agentName, interfaceName, fingerprintHex, rules, onSaved, onClose }: {
  agentName?: string
  interfaceName?: string
  fingerprintHex?: string
  rules?: Acl[] | null
  onSaved?: () => void
  onClose: () => void
}) {
  const peers = usePolling(api.peers)
  const interfaces = usePolling(api.interfaces)
  const action = useAction(() => {
    onSaved?.()
    onClose()
  })
  const [client, setClient] = useState(chosen(fingerprintHex ?? ''))
  const [agent, setAgent] = useState(chosen(agentName ?? ''))
  const [iface, setIface] = useState(chosen(interfaceName ?? ''))
  const [level, setLevel] = useState<AclLevel>('r')
  const objectFixed = agentName !== undefined && interfaceName !== undefined

  const subject = client.text.trim() === ANY ? ANY : normalizeFingerprint(client.text)
  const agentText = agent.text.trim()
  const ifaceText = iface.text.trim()
  const replaced = rules?.find((rule) =>
    rule.fingerprintHex === subject && rule.agentName === agentText && rule.interfaceName === ifaceText)

  const grant = () => {
    if (!subject) return action.setError('Choose a client')
    const invalid = subject === ANY ? null : fingerprintError(subject)
    if (invalid) return action.setError(invalid)
    if (!agentText || !ifaceText) return action.setError('Choose the agent and the interface')
    action.run(() => api.aclSet(subject, agentText, ifaceText, level), `Rule saved for ${objectText(agentText, ifaceText)}`)
  }

  return (
    <FormDialog
      title={objectFixed ? `Grant access · ${agentName}/${interfaceName}` : 'Add rule'}
      submitLabel={objectFixed ? 'Grant' : 'Add rule'}
      pendingLabel="Saving…"
      pending={action.pending}
      error={action.error}
      onSubmit={grant}
      onClose={onClose}
    >
      <ChoiceField
        label="Client"
        hint="Connected clients are listed. Paste a fingerprint for one that is not connected yet."
        choices={clientChoices(peers.data)}
        value={client}
        onChange={setClient}
        otherLabel="Paste a fingerprint…"
        otherPlaceholder="fingerprint, 64 hex characters"
      />
      {!objectFixed && (
        <div className="grid gap-3 sm:grid-cols-2">
          <ChoiceField
            label="Agent"
            choices={agentChoices(interfaces.data)}
            value={agent}
            onChange={setAgent}
            otherLabel="Another agent…"
            otherPlaceholder="agent name"
          />
          <ChoiceField
            label="Interface"
            choices={interfaceChoices(interfaces.data, agentText)}
            value={iface}
            onChange={setIface}
            otherLabel="Another interface…"
            otherPlaceholder="interface name"
          />
        </div>
      )}
      <LevelChoice value={level} onChange={setLevel} />
      {unknownObject(interfaces.data, agentText, ifaceText) && (
        <p className="text-sm text-amber-700">
          {agentText}/{ifaceText} is not connected right now. The rule applies once it appears: check the spelling.
        </p>
      )}
      {replaced && <p className="text-sm text-amber-700">This client already has a rule here. Saving replaces its level.</p>}
    </FormDialog>
  )
}

function LevelChoice({ value, onChange }: { value: AclLevel; onChange: (level: AclLevel) => void }) {
  return (
    <fieldset className="space-y-2">
      <legend className="mb-1.5 text-sm font-medium text-gray-800">Level</legend>
      {LEVELS.map((level) => (
        <label
          key={level.value}
          className={cn(
            'flex cursor-pointer gap-3 rounded-lg border px-3 py-2',
            level.value === value ? 'border-primary-600 bg-primary-50' : 'border-gray-200 hover:bg-gray-50',
          )}
        >
          <input
            type="radio"
            name="level"
            className="mt-1 self-start accent-primary-600"
            checked={level.value === value}
            onChange={() => onChange(level.value)}
          />
          <span>
            <span className="block text-sm font-semibold text-gray-900">{level.label}</span>
            <span className="block text-xs text-gray-600">{level.description}</span>
          </span>
        </label>
      ))}
    </fieldset>
  )
}

function clientChoices(peers: Peer[] | null): Choice[] {
  const connected = [...clientNames(peers)].map(([fingerprint, name]) => ({
    value: fingerprint,
    label: name ? `${name} (${middleFp(fingerprint)})` : middleFp(fingerprint),
  }))
  return [{ value: ANY, label: 'Any client without a rule of its own' }, ...connected]
}

function agentChoices(interfaces: Interface[] | null): Choice[] {
  const names = [...new Set((interfaces ?? []).map((i) => i.agentName))]
  return [{ value: ANY, label: 'Any agent' }, ...names.map(sameLabel)]
}

function interfaceChoices(interfaces: Interface[] | null, agent: string): Choice[] {
  const scoped = (interfaces ?? []).filter((i) => agent === ANY || !agent || i.agentName === agent)
  const names = [...new Set(scoped.map((i) => i.interfaceName))]
  return [{ value: ANY, label: 'Any interface' }, ...names.map(sameLabel)]
}
