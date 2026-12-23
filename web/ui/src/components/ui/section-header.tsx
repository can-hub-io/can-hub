import { type ReactNode } from 'react'
import { Plus } from 'lucide-react'
import { Button } from './button'

export function SectionHeader({ title, description, addLabel, onAdd }: {
  title?: string
  description?: ReactNode
  addLabel: string
  onAdd: () => void
}) {
  return (
    <div className="flex flex-wrap items-end justify-between gap-3">
      <div className="max-w-3xl space-y-1">
        {title && <h2 className="text-base font-semibold text-gray-900">{title}</h2>}
        {description && <p className="text-sm text-gray-600">{description}</p>}
      </div>
      <Button className="ml-auto" onClick={onAdd}><Plus size={15} aria-hidden="true" />{addLabel}</Button>
    </div>
  )
}
