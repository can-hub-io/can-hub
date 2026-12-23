import { useState, type ReactNode } from 'react'
import * as Menu from '@radix-ui/react-dropdown-menu'
import { Ellipsis } from 'lucide-react'
import { cn } from '../../lib/utils'
import { Button } from './button'
import { ConfirmDialog, type Confirmation } from './confirm'

export interface RowAction {
  label: string
  onSelect: () => void
  // Asked before running it, for an action that destroys something.
  confirm?: Confirmation
}

export function RowMenu({ label, actions, disabled }: { label: string; actions: RowAction[]; disabled?: boolean }): ReactNode {
  const [confirming, setConfirming] = useState<RowAction | null>(null)

  return (
    <>
      <Menu.Root>
        <Menu.Trigger asChild>
          <Button variant="ghost" size="icon" className="h-8 w-8" aria-label={label} disabled={disabled}>
            <Ellipsis size={16} aria-hidden="true" />
          </Button>
        </Menu.Trigger>
        <Menu.Portal>
          <Menu.Content align="end" sideOffset={4} className="z-40 min-w-36 rounded-md border border-gray-200 bg-white p-1 shadow-lg">
            {actions.map((action) => (
              <Menu.Item
                key={action.label}
                className={cn(
                  'cursor-pointer rounded px-3 py-1.5 text-sm outline-none data-[highlighted]:bg-gray-100',
                  action.confirm ? 'text-red-700' : 'text-gray-800',
                )}
                onSelect={() => (action.confirm ? setConfirming(action) : action.onSelect())}
              >
                {action.label}
              </Menu.Item>
            ))}
          </Menu.Content>
        </Menu.Portal>
      </Menu.Root>
      {confirming?.confirm && (
        <ConfirmDialog {...confirming.confirm} destructive onConfirm={confirming.onSelect} onClose={() => setConfirming(null)} />
      )}
    </>
  )
}
