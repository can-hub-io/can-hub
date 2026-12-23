import { useEffect, useMemo, useState } from 'react'
import {
  Activity, ArrowRightLeft, Cable, Cpu, DoorClosed, Fingerprint, LayoutDashboard, Lock, Menu, Plug, ScrollText, Share2,
  Users as UsersIcon, type LucideIcon,
} from 'lucide-react'
import { api, PERMISSION, setUnauthorizedHandler, type AuthState } from './api'
import { useAuth, usePolling, useTelemetry } from './hooks'
import { can, TELEMETRY_WINDOW_MS } from './lib'
import { Sidebar, type NavItem } from './components/layout/Sidebar'
import { Acls } from './components/Acls'
import { Agents } from './components/Agents'
import { Audit } from './components/Audit'
import { Bridges } from './components/Bridges'
import { Bootstrap, Login } from './components/Login'
import { ChangePassword } from './components/ChangePassword'
import { Clients } from './components/Clients'
import { Dashboard } from './components/Dashboard'
import { HubConnection } from './components/ui/hub-connection'
import { Interfaces } from './components/Interfaces'
import { Live } from './components/Live'
import { Peers } from './components/Peers'
import { Pending } from './components/Pending'
import { Pins } from './components/Pins'
import { Users } from './components/Users'

type Tab = 'dashboard' | 'peers' | 'agents' | 'clients' | 'interfaces' | 'live' | 'pins' | 'pending' | 'acls' | 'bridges' | 'users' | 'audit'

interface NavEntry {
  id: Tab
  label: string
  icon: LucideIcon
  permission: string
  section: string
}

const NAV: NavEntry[] = [
  { id: 'dashboard', label: 'Dashboard', icon: LayoutDashboard, permission: PERMISSION.viewsRead, section: 'Monitor' },
  { id: 'peers', label: 'Peers', icon: Share2, permission: PERMISSION.viewsRead, section: 'Monitor' },
  { id: 'agents', label: 'Agents', icon: Cpu, permission: PERMISSION.viewsRead, section: 'Monitor' },
  { id: 'clients', label: 'Clients', icon: Plug, permission: PERMISSION.viewsRead, section: 'Monitor' },
  { id: 'interfaces', label: 'Interfaces', icon: Cable, permission: PERMISSION.viewsRead, section: 'Monitor' },
  { id: 'live', label: 'Live', icon: Activity, permission: PERMISSION.framesRead, section: 'Monitor' },
  { id: 'bridges', label: 'Bridges', icon: ArrowRightLeft, permission: PERMISSION.bridgesManage, section: 'Monitor' },
  { id: 'pending', label: 'Pending', icon: DoorClosed, permission: PERMISSION.pinsManage, section: 'Access' },
  { id: 'pins', label: 'Pins', icon: Fingerprint, permission: PERMISSION.pinsManage, section: 'Access' },
  { id: 'acls', label: 'ACLs', icon: Lock, permission: PERMISSION.aclManage, section: 'Access' },
  { id: 'users', label: 'Users', icon: UsersIcon, permission: PERMISSION.usersManage, section: 'Panel' },
  { id: 'audit', label: 'Audit', icon: ScrollText, permission: PERMISSION.usersManage, section: 'Panel' },
]

function App() {
  const { state, reload } = useAuth()
  useEffect(() => {
    setUnauthorizedHandler(reload)
    return () => setUnauthorizedHandler(null)
  }, [reload])

  if (!state) return <p className="p-8 text-gray-500">Loading…</p>
  if (state.needsBootstrap) return <Bootstrap onDone={reload} />
  if (!state.authenticated) return <Login onDone={reload} />
  return <Console auth={state} onLogout={reload} />
}

function Console({ auth, onLogout }: { auth: AuthState; onLogout: () => void }) {
  const allowed = useMemo(() => NAV.filter((item) => auth.permissions.includes(item.permission)), [auth.permissions])
  const [tab, setTab] = useState<Tab>(() => {
    const fromHash = window.location.hash.replace(/^#/, '') as Tab
    return allowed.find((item) => item.id === fromHash)?.id ?? allowed[0]?.id ?? 'dashboard'
  })
  const [changingPassword, setChangingPassword] = useState(false)
  const [navOpen, setNavOpen] = useState(false)

  useEffect(() => {
    window.location.hash = tab
  }, [tab])

  useEffect(() => {
    const followHash = () => {
      const fromHash = window.location.hash.replace(/^#/, '')
      const target = allowed.find((item) => item.id === fromHash)
      if (target) setTab(target.id)
    }
    window.addEventListener('hashchange', followHash)
    return () => window.removeEventListener('hashchange', followHash)
  }, [allowed])

  const logout = async () => {
    await api.logout()
    onLogout()
  }

  const allowViews = can(auth.permissions, PERMISSION.viewsRead)
  const allowPins = can(auth.permissions, PERMISSION.pinsManage)
  const status = usePolling(allowViews ? api.status : noStatus)
  const pendingCount = usePendingCount(allowPins)
  const samples = useTelemetry(TELEMETRY_WINDOW_MS, tab === 'dashboard')
  const navItems: NavItem[] = allowed.map(({ id, label, icon, section }) => ({
    id, label, icon, section, count: id === 'pending' ? pendingCount : undefined,
  }))
  const current = allowed.find((item) => item.id === tab)

  return (
    <div className="flex h-screen bg-gray-50">
      <Sidebar
        items={navItems}
        active={tab}
        onSelect={(id) => setTab(id as Tab)}
        user={auth.user}
        onChangePassword={() => setChangingPassword(true)}
        onLogout={logout}
        open={navOpen}
        onClose={() => setNavOpen(false)}
      />
      <main className="flex-1 overflow-y-auto">
        <header className="sticky top-0 z-30 flex min-h-[61px] flex-wrap items-center gap-2 border-b border-gray-200 bg-gray-50 px-6 py-3">
          <button
            type="button"
            aria-label="Open the navigation"
            className="-ml-1 rounded-md p-1.5 text-gray-600 hover:bg-gray-200 md:hidden"
            onClick={() => setNavOpen(true)}
          >
            <Menu size={20} />
          </button>
          <h1 className="mr-auto text-xl font-semibold text-gray-900">{current?.label ?? 'can-hub'}</h1>
          {allowViews && <HubConnection error={status.error} updatedAt={status.updatedAt} />}
        </header>
        <div className="max-w-[1600px] px-6 py-6">
          {allowed.length === 0 ? (
            <p className="text-gray-500">Your account has no permissions yet. Ask an administrator to add you to a group.</p>
          ) : (
            <>
              {tab === 'dashboard' && <Dashboard samples={samples} status={status.data} pendingCount={allowPins ? pendingCount : null} />}
              {tab === 'peers' && <Peers permissions={auth.permissions} />}
              {tab === 'agents' && <Agents permissions={auth.permissions} />}
              {tab === 'clients' && <Clients permissions={auth.permissions} />}
              {tab === 'interfaces' && <Interfaces permissions={auth.permissions} />}
              {tab === 'live' && <Live />}
              {tab === 'pins' && <Pins />}
              {tab === 'pending' && <Pending permissions={auth.permissions} />}
              {tab === 'acls' && <Acls />}
              {tab === 'bridges' && <Bridges />}
              {tab === 'users' && <Users currentUser={auth.user} />}
              {tab === 'audit' && <Audit />}
            </>
          )}
        </div>
      </main>
      {changingPassword && <ChangePassword onClose={() => setChangingPassword(false)} />}
    </div>
  )
}

const PENDING_POLL_MS = 10000
const noRejected = async () => []
const noStatus = async () => null

function usePendingCount(allowed: boolean): number {
  const { data } = usePolling(allowed ? api.rejected : noRejected, PENDING_POLL_MS)
  return data?.length ?? 0
}

export default App
