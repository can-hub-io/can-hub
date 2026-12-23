import { useEffect } from 'react'
import { type LucideIcon, KeyRound, LogOut } from 'lucide-react'
import { cn } from '../../lib/utils'
import { Logo } from '../ui/Logo'

export interface NavItem {
  id: string
  label: string
  icon: LucideIcon
  section: string
  count?: number
}

export function Sidebar({ items, active, onSelect, user, onChangePassword, onLogout, open, onClose }: {
  items: NavItem[]
  active: string
  onSelect: (id: string) => void
  user: string | null
  onChangePassword: () => void
  onLogout: () => void
  open: boolean
  onClose: () => void
}) {
  const initials = (user ?? '?').slice(0, 2).toUpperCase()

  useEffect(() => {
    if (!open) return
    const onKey = (event: KeyboardEvent) => event.key === 'Escape' && onClose()
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [open, onClose])

  return (
    <>
      {open && (
        <div
          className="fixed inset-0 z-40 bg-black/40 md:hidden"
          aria-hidden="true"
          onClick={onClose}
        />
      )}
      <aside
        className={cn(
          'fixed inset-y-0 left-0 z-50 flex h-screen w-56 shrink-0 flex-col border-r border-gray-200 bg-white transition-transform',
          'md:visible md:static md:translate-x-0',
          open ? 'visible translate-x-0' : 'invisible -translate-x-full',
        )}
      >
        <div className="flex items-center gap-2 border-b border-gray-100 px-5 py-4">
          <Logo size={28} />
          <div className="font-semibold tracking-tight text-gray-900">can-hub</div>
        </div>

        <nav aria-label="Sections" className="flex-1 space-y-5 overflow-y-auto px-3 py-4">
          {sectionsOf(items).map((section) => (
            <div key={section.name} className="space-y-0.5">
              <div className="px-3 pb-1 text-xs font-semibold text-gray-500">{section.name}</div>
              {section.items.map(({ id, label, icon: Icon, count }) => (
                <button
                  key={id}
                  aria-current={id === active ? 'page' : undefined}
                  onClick={() => {
                    onSelect(id)
                    onClose()
                  }}
                  className={cn(
                    'flex w-full items-center gap-3 rounded-md px-3 py-2 text-sm font-medium transition-colors',
                    id === active
                      ? 'bg-primary-50 text-primary-700'
                      : 'text-gray-600 hover:bg-gray-100 hover:text-gray-900',
                  )}
                >
                  <Icon size={16} />
                  {label}
                  {!!count && (
                    <span className="ml-auto rounded-full bg-amber-100 px-2 text-xs font-semibold text-amber-800">{count}</span>
                  )}
                </button>
              ))}
            </div>
          ))}
        </nav>

        <div className="flex items-center gap-2 border-t border-gray-100 p-3">
          <div className="flex h-8 w-8 shrink-0 items-center justify-center rounded-full bg-primary-100 text-xs font-bold text-primary-700">
            {initials}
          </div>
          <span className="flex-1 truncate text-sm font-medium text-gray-800" title={user ?? undefined}>{user}</span>
          <IconButton
            label="Change password"
            icon={KeyRound}
            onClick={() => {
              onChangePassword()
              onClose()
            }}
          />
          <IconButton label="Sign out" icon={LogOut} onClick={onLogout} />
        </div>
      </aside>
    </>
  )
}

function IconButton({ label, icon: Icon, onClick }: { label: string; icon: LucideIcon; onClick: () => void }) {
  return (
    <button
      type="button"
      aria-label={label}
      title={label}
      className="rounded-md p-2 text-gray-600 hover:bg-gray-100 hover:text-gray-900"
      onClick={onClick}
    >
      <Icon size={16} aria-hidden="true" />
    </button>
  )
}

function sectionsOf(items: NavItem[]): { name: string; items: NavItem[] }[] {
  const names = [...new Set(items.map((item) => item.section))]
  return names.map((name) => ({ name, items: items.filter((item) => item.section === name) }))
}
