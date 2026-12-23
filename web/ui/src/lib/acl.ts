import { type AclLevel, type Peer } from '../api'

export const ANY = '*'

export interface LevelInfo {
  value: AclLevel
  label: string
  description: string
  variant: 'secondary' | 'primary' | 'warning' | 'destructive'
}

// Weakest first: the order the table sorts levels by.
export const LEVELS: LevelInfo[] = [
  { value: 'none', label: 'No access', description: 'Cannot open the bus', variant: 'secondary' },
  { value: 'r', label: 'Read', description: 'Receives frames', variant: 'primary' },
  { value: 'rw', label: 'Read and write', description: 'Receives and sends frames', variant: 'warning' },
  { value: 'rwa', label: 'Full control', description: 'Also changes bitrate and mode', variant: 'destructive' },
]

export const levelRank = (level: string) => LEVELS.findIndex((info) => info.value === level)

// The names connected clients give themselves, by fingerprint. One identity
// may hold several sessions under different names.
export function clientNames(peers: Peer[] | null): Map<string, string> {
  const names = new Map<string, string>()
  for (const peer of peers ?? []) {
    if (peer.role !== 'client' || !peer.fingerprintHex) continue
    const known = names.get(peer.fingerprintHex)
    const isNew = peer.agentName && !known?.split(', ').includes(peer.agentName)
    if (isNew) names.set(peer.fingerprintHex, known ? `${known}, ${peer.agentName}` : peer.agentName)
    else if (known === undefined) names.set(peer.fingerprintHex, '')
  }
  return names
}

export function objectText(agentName: string, interfaceName: string): string {
  if (agentName === ANY && interfaceName === ANY) return 'Every interface'
  if (interfaceName === ANY) return `Every interface of ${agentName}`
  if (agentName === ANY) return `${interfaceName} of every agent`
  return `${agentName}/${interfaceName}`
}
