import { type ReactNode } from 'react'
import { useAction, usePolling } from '../hooks'
import { DataTable, type Column } from './ui/data-table'
import { PollError } from './ui/poll-error'

export function DataView<T>({ fetcher, columns, rowKey, searchLabel, actions }: {
  fetcher: () => Promise<T[]>
  columns: Column<T>[]
  rowKey: (row: T) => string | number
  searchLabel: string
  actions?: (row: T, run: (action: () => Promise<void>, done?: string) => void, pending: boolean) => ReactNode
}) {
  const { data, error, updatedAt, refresh } = usePolling(fetcher)
  const action = useAction(refresh)
  if (!data && error) return <PollError error={error} updatedAt={updatedAt} />
  return (
    <div className="space-y-3">
      <PollError error={error} updatedAt={updatedAt} />
      {action.error && <p className="text-sm text-red-600">{action.error}</p>}
      <DataTable<T>
        rows={data}
        columns={columns}
        rowKey={rowKey}
        searchLabel={searchLabel}
        actions={actions && ((row) => actions(row, action.run, action.pending))}
      />
    </div>
  )
}
