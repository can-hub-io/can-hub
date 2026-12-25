// Typed REST client mirroring the daemon DTOs (camelCase JSON).

export interface Status {
  peerCount: number
  agentCount: number
  clientCount: number
  interfaceCount: number
  groupCount: number
  receiveOverflows: number
  framesReceived: number
  framesForwarded: number
  framesDropped: number
  framesUnroutable: number
}

export interface Peer {
  peerId: number
  role: string
  transport: string
  softwareVersion: string
  agentName: string
  origin: string
  fingerprintHex: string
  uptimeSeconds: number
  framesForwarded: number
  framesDropped: number
}

export interface Agent {
  peerId: number
  interfaceCount: number
  agentName: string
  fingerprintHex: string
  pinned: boolean
}

export interface Client {
  peerId: number
  interfaceId: number
  channel: number | null
  agentName: string
  interfaceName: string
  framesForwarded: number
  framesDropped: number
}

export interface Interface {
  interfaceId: number
  subscriberCount: number
  mode: 'unknown' | 'classic' | 'fd'
  framesReceived: number
  txDropped: number
  agentName: string
  interfaceName: string
}

export interface Acl {
  fingerprintHex: string
  agentName: string
  interfaceName: string
  level: string
}

export interface BridgeEndpoint {
  agentName: string
  interfaceName: string
}

export interface CanFilter {
  canId: number
  canMask: number
}

export interface Bridge {
  source: BridgeEndpoint
  destination: BridgeEndpoint
  filters: CanFilter[]
  sourceOnline: boolean
  destinationOnline: boolean
  forwarded: number
  dropped: number
}

export interface LiveFrame {
  canId: number
  extended: boolean
  kind: 'classic' | 'fd' | 'remote' | 'error'
  timestampUs: number
  length: number
  // Payload in hex, two digits a byte.
  data: string
}

export interface LiveBatch {
  frames: LiveFrame[]
  lost: number
}

export type MemberDirection = 'both' | 'sends' | 'receives'

export interface BridgeGroupMember extends BridgeEndpoint {
  online: boolean
  direction: MemberDirection
  filters: CanFilter[]
}

export interface BridgeGroup {
  name: string
  filters: CanFilter[]
  members: BridgeGroupMember[]
  forwarded: number
  dropped: number
}

export interface Pin {
  agentName: string
  fingerprintHex: string
}

export interface Rejected {
  role: 'agent' | 'client'
  reason: 'not-allowed' | 'fingerprint-mismatch'
  attempts: number
  lastSeenSeconds: number
  name: string
  fingerprintHex: string
  origin: string
}

export interface AuthState {
  needsBootstrap: boolean
  authenticated: boolean
  user: string | null
  permissions: string[]
  csrfToken: string | null
}

export interface AuditEntry {
  at: number
  actor: string
  action: string
  target: string
  status: number
}

// CSRF token from the current session, echoed on mutating requests.
let csrfToken: string | null = null

// Called when any request comes back 401, so the app can drop to the login
// screen (and stop the telemetry socket) the moment a session expires.
let unauthorizedHandler: (() => void) | null = null
export function setUnauthorizedHandler(handler: (() => void) | null) {
  unauthorizedHandler = handler
}

function noteStatus(status: number) {
  if (status === 401) unauthorizedHandler?.()
}

export interface ManagedUser {
  id: number
  name: string
  enabled: boolean
  groupIds: number[]
}

export interface ManagedGroup {
  id: number
  name: string
  permissions: string[]
}

export interface InterfaceRate {
  interfaceId: number
  agentName: string
  interfaceName: string
  framesReceived: number
  framesPerS: number
}

export interface TransactionKpis {
  active: number
  stepsPerS: number
  successRatio: number | null
  leaseDrops: number
}

export interface TransactionRow {
  interface: string
  clientPeerId: number
  clientName: string | null
  state: 'pending' | 'active'
  exclusive: boolean
  completedSteps: number
  bytesInFlight: number
  ageMs: number
  progressAgeMs: number | null
}

export interface TelemetryFrame {
  received: number
  forwarded: number
  dropped: number
  unroutable: number
  rates: {
    receivedPerS: number
    forwardedPerS: number
    droppedPerS: number
    unroutablePerS: number
  }
  interfaces: InterfaceRate[]
  transactions: TransactionKpis
  transactionsInFlight: TransactionRow[]
}

// The error of a poll that never reached can-hub-web, as opposed to one the
// daemon answered because the hub does not.
export const PANEL_UNREACHABLE = 'can-hub-web is not responding'

async function getJson<T>(path: string): Promise<T> {
  const response = await fetch(path).catch(() => {
    throw new Error(PANEL_UNREACHABLE)
  })
  if (!response.ok) {
    noteStatus(response.status)
    const detail = await response.json().catch(() => null)
    throw new Error(detail?.error ?? `request failed (${response.status})`)
  }
  return response.json() as Promise<T>
}

function mutatingHeaders(hasBody: boolean): Record<string, string> {
  const headers: Record<string, string> = {}
  if (hasBody) headers['content-type'] = 'application/json'
  if (csrfToken) headers['x-csrf-token'] = csrfToken
  return headers
}

async function send(path: string, method: string, body?: unknown): Promise<void> {
  const response = await fetch(path, {
    method,
    headers: mutatingHeaders(body !== undefined),
    body: body === undefined ? undefined : JSON.stringify(body),
  })
  if (!response.ok) {
    noteStatus(response.status)
    const detail = await response.json().catch(() => null)
    throw new Error(detail?.error ?? `request failed (${response.status})`)
  }
}

async function sendJson<T extends { csrfToken?: string | null }>(
  path: string,
  method: string,
  body: unknown,
): Promise<T> {
  const response = await fetch(path, {
    method,
    headers: mutatingHeaders(true),
    body: JSON.stringify(body),
  })
  if (!response.ok) {
    noteStatus(response.status)
    const detail = await response.json().catch(() => null)
    throw new Error(detail?.error ?? `request failed (${response.status})`)
  }
  const result = (await response.json()) as T
  if ('csrfToken' in result) csrfToken = result.csrfToken ?? null
  return result
}

export type AclLevel = 'none' | 'r' | 'rw' | 'rwa'

export const CAN_MODES = ['fd', 'listenOnly', 'loopback', 'oneShot', 'tripleSampling', 'berrReporting'] as const
export type CanMode = (typeof CAN_MODES)[number]

export const TIMING_MEMBERS = ['tq', 'propSeg', 'phaseSeg1', 'phaseSeg2', 'sjw', 'brp'] as const
export type TimingMember = (typeof TIMING_MEMBERS)[number]
export type BitTiming = Partial<Record<TimingMember, number>>

// What the device reports: a key is absent when it reports nothing (a vcan has
// no bit timing). Sample points are fractions (0.875).
export interface InterfaceSettings {
  up?: boolean
  state?: string
  bitrate?: number
  samplePoint?: number
  dataBitrate?: number
  dataSamplePoint?: number
  restartMs?: number
  txqueuelen?: number
  termination?: number
  bitTiming?: BitTiming
  dataBitTiming?: BitTiming
  modes: Partial<Record<CanMode, boolean>>
}

// What to change, all applied in one step; absent keys are left as they are.
export type InterfaceSettingsChange = Partial<Omit<InterfaceSettings, 'state'>>

export const api = {
  status: () => getJson<Status>('/api/status'),
  peers: () => getJson<Peer[]>('/api/peers'),
  agents: () => getJson<Agent[]>('/api/agents'),
  clients: () => getJson<Client[]>('/api/clients'),
  interfaces: () => getJson<Interface[]>('/api/interfaces'),
  acls: () => getJson<Acl[]>('/api/acls'),
  pins: () => getJson<Pin[]>('/api/pins'),
  rejected: () => getJson<Rejected[]>('/api/rejected'),
  bridges: () => getJson<Bridge[]>('/api/bridges'),
  bridgeGroups: () => getJson<BridgeGroup[]>('/api/bridge-groups'),

  kickPeer: (peerId: number) => send(`/api/peers/${peerId}/kick`, 'POST'),
  kickAgent: (name: string) => send(`/api/agents/${encodeURIComponent(name)}/kick`, 'POST'),
  pinAdd: (agentName: string, fingerprintHex: string) =>
    send('/api/pins', 'POST', { agentName, fingerprintHex }),
  pinReplace: (name: string, fingerprintHex: string) =>
    send(`/api/pins/${encodeURIComponent(name)}`, 'PUT', { fingerprintHex }),
  pinDelete: (name: string) => send(`/api/pins/${encodeURIComponent(name)}`, 'DELETE'),
  aclSet: (fingerprintHex: string, agentName: string, interfaceName: string, level: AclLevel) =>
    send('/api/acls', 'POST', { fingerprintHex, agentName, interfaceName, level }),
  aclRevoke: (fingerprintHex: string, agentName: string, interfaceName: string) =>
    send('/api/acls/revoke', 'POST', { fingerprintHex, agentName, interfaceName }),
  liveBuses: () => getJson<BridgeEndpoint[]>('/api/frames/buses'),
  bridgeSet: (source: BridgeEndpoint, destination: BridgeEndpoint, filters: CanFilter[]) =>
    send('/api/bridges', 'POST', { source, destination, filters }),
  bridgeDelete: (source: BridgeEndpoint, destination: BridgeEndpoint) =>
    send('/api/bridges/delete', 'POST', { source, destination }),
  bridgeGroupSet: (name: string, filters: CanFilter[]) => send('/api/bridge-groups', 'POST', { name, filters }),
  bridgeGroupDelete: (name: string) => send('/api/bridge-groups/delete', 'POST', { name }),
  bridgeGroupJoin: (name: string, member: BridgeEndpoint, direction: MemberDirection, filters: CanFilter[]) =>
    send('/api/bridge-groups/members', 'POST', { name, member, direction, filters }),
  bridgeGroupLeave: (name: string, member: BridgeEndpoint) =>
    send('/api/bridge-groups/members/delete', 'POST', { name, member }),
  interfaceSettings: (agentName: string, interfaceName: string) =>
    getJson<InterfaceSettings>(
      `/api/interfaces/${encodeURIComponent(agentName)}/${encodeURIComponent(interfaceName)}/settings`,
    ),
  interfaceConfig: (agentName: string, interfaceName: string, settings: InterfaceSettingsChange) =>
    send('/api/interfaces/config', 'POST', { agentName, interfaceName, settings }),

  // auth
  authState: async () => {
    const state = await getJson<AuthState>('/api/auth/state')
    csrfToken = state.csrfToken
    return state
  },
  login: (name: string, password: string) => sendJson<AuthState>('/api/login', 'POST', { name, password }),
  setup: (name: string, password: string) => sendJson<AuthState>('/api/setup', 'POST', { name, password }),
  logout: async () => {
    await send('/api/logout', 'POST')
    csrfToken = null
  },
  changeOwnPassword: (currentPassword: string, newPassword: string) =>
    send('/api/auth/password', 'POST', { currentPassword, newPassword }),
  listAudit: () => getJson<AuditEntry[]>('/api/audit'),

  // user/group management
  listPermissions: () => getJson<string[]>('/api/permissions'),
  listManagedUsers: () => getJson<ManagedUser[]>('/api/users'),
  createManagedUser: (name: string, password: string) => send('/api/users', 'POST', { name, password }),
  deleteManagedUser: (id: number) => send(`/api/users/${id}`, 'DELETE'),
  updateManagedUser: (id: number, enabled: boolean, groupIds: number[]) =>
    send(`/api/users/${id}`, 'PUT', { enabled, groupIds }),
  resetUserPassword: (id: number, password: string) => send(`/api/users/${id}/password`, 'POST', { password }),
  listManagedGroups: () => getJson<ManagedGroup[]>('/api/groups'),
  createManagedGroup: (name: string) => send('/api/groups', 'POST', { name }),
  deleteManagedGroup: (id: number) => send(`/api/groups/${id}`, 'DELETE'),
  setGroupPermissions: (id: number, permissions: string[]) =>
    send(`/api/groups/${id}/permissions`, 'PUT', { permissions }),
}

// Permission class required to see each tab.
export const PERMISSION = {
  viewsRead: 'views.read',
  framesRead: 'frames.read',
  peersKick: 'peers.kick',
  interfacesConfig: 'interfaces.config',
  pinsManage: 'pins.manage',
  aclManage: 'acl.manage',
  bridgesManage: 'bridges.manage',
  usersManage: 'users.manage',
} as const

export const telemetryUrl = () => socketUrl('/api/telemetry/ws')

export function liveFramesUrl(bus: BridgeEndpoint, filters: CanFilter[]): string {
  const pairs = filters.map(({ canId, canMask }) => `${canId.toString(16)}:${canMask.toString(16)}`)
  const query = new URLSearchParams({ agentName: bus.agentName, interfaceName: bus.interfaceName, filters: pairs.join(',') })
  return socketUrl(`/api/frames/ws?${query}`)
}

function socketUrl(path: string): string {
  const scheme = window.location.protocol === 'https:' ? 'wss' : 'ws'
  return `${scheme}://${window.location.host}${path}`
}
