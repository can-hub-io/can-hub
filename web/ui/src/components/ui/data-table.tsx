import { useMemo, useState, type ReactNode } from 'react'
import { ArrowDown, ArrowUp, ArrowUpDown, Search } from 'lucide-react'
import { cn } from '../../lib/utils'
import { Input } from './input'
import { Table, Tbody, Td, Th, Thead, Tr } from './table'

type SortValue = string | number | null | undefined

export interface Column<T> {
  header: string
  render: (row: T) => ReactNode
  // What the column sorts by; without it the header is plain text.
  sort?: (row: T) => SortValue
  // Text the search box looks into, on top of what `sort` returns as a string.
  search?: (row: T) => string
  num?: boolean
  className?: string
}

interface SortState {
  header: string
  descending: boolean
}

export function DataTable<T>({ rows, columns, rowKey, actions, searchLabel, loadingText = 'Loading…', emptyText = 'None.' }: {
  rows: T[] | null
  columns: Column<T>[]
  rowKey: (row: T, index: number) => string | number
  actions?: (row: T) => ReactNode
  searchLabel?: string
  loadingText?: string
  emptyText?: string
}) {
  const [query, setQuery] = useState('')
  const [sorting, setSorting] = useState<SortState | null>(null)
  const shown = useMemo(() => sortRows(filterRows(rows ?? [], columns, query), columns, sorting), [rows, columns, query, sorting])
  const total = rows?.length ?? 0

  return (
    <div className="space-y-3">
      {searchLabel && (
        <div className="flex flex-wrap items-center gap-3">
          <div className="relative w-full max-w-xs">
            <Search size={15} aria-hidden="true" className="pointer-events-none absolute left-3 top-2.5 text-gray-500" />
            <Input
              type="search"
              className="pl-9"
              aria-label={searchLabel}
              placeholder={searchLabel}
              value={query}
              onChange={(event) => setQuery(event.target.value)}
            />
          </div>
          {rows && <span role="status" className="text-sm text-gray-600">{countText(shown.length, total)}</span>}
        </div>
      )}
      <Table>
        <Thead>
          <Tr className="hover:bg-transparent">
            {columns.map((column) => (
              <HeaderCell key={column.header} column={column} sorting={sorting} onSort={setSorting} />
            ))}
            {actions && <Th className="sticky right-0 bg-gray-50"><span className="sr-only">Actions</span></Th>}
          </Tr>
        </Thead>
        <Tbody>
          {shown.map((row, index) => (
            <Tr key={rowKey(row, index)} className="group">
              {columns.map((column) => (
                <Td key={column.header} className={cn(column.num && 'text-right tabular-nums', column.className)}>
                  {column.render(row)}
                </Td>
              ))}
              {actions && <Td className="sticky right-0 bg-white group-hover:bg-gray-50"><div className="flex justify-end gap-2">{actions(row)}</div></Td>}
            </Tr>
          ))}
          {shown.length === 0 && (
            <Tr className="hover:bg-transparent">
              <Td className="text-gray-500" colSpan={columns.length + (actions ? 1 : 0)}>
                {emptyMessage(rows, loadingText, emptyText)}
              </Td>
            </Tr>
          )}
        </Tbody>
      </Table>
    </div>
  )
}

function HeaderCell<T>({ column, sorting, onSort }: {
  column: Column<T>
  sorting: SortState | null
  onSort: (sorting: SortState) => void
}) {
  const alignment = column.num ? 'text-right' : ''
  if (!column.sort) return <Th className={alignment}>{column.header}</Th>

  const active = sorting?.header === column.header
  const descending = active && sorting.descending
  const Icon = !active ? ArrowUpDown : descending ? ArrowDown : ArrowUp
  const next = { header: column.header, descending: active ? !descending : Boolean(column.num) }
  return (
    <Th className={alignment} aria-sort={!active ? 'none' : descending ? 'descending' : 'ascending'}>
      <button
        type="button"
        className={cn('inline-flex items-center gap-1 rounded font-semibold hover:text-gray-900', active && 'text-primary-700')}
        onClick={() => onSort(next)}
      >
        {column.header}
        <Icon size={12} aria-hidden="true" />
      </button>
    </Th>
  )
}

function filterRows<T>(rows: T[], columns: Column<T>[], query: string): T[] {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean)
  if (words.length === 0) return rows
  return rows.filter((row) => {
    const text = columns.map((column) => searchTextOf(row, column)).join(' ').toLowerCase()
    return words.every((word) => text.includes(word))
  })
}

function searchTextOf<T>(row: T, column: Column<T>): string {
  const value = column.sort?.(row)
  const sortText = typeof value === 'string' ? value : ''
  return `${sortText} ${column.search?.(row) ?? ''}`
}

function sortRows<T>(rows: T[], columns: Column<T>[], sorting: SortState | null): T[] {
  const valueOf = columns.find((column) => column.header === sorting?.header)?.sort
  if (!valueOf || !sorting) return rows
  const direction = sorting.descending ? -1 : 1
  return [...rows].sort((a, b) => compare(valueOf(a), valueOf(b), direction))
}

// Rows without a value go last in both directions.
function compare(a: SortValue, b: SortValue, direction: number): number {
  const missingA = a == null || a === ''
  const missingB = b == null || b === ''
  if (missingA || missingB) return Number(missingA) - Number(missingB)
  if (typeof a === 'number' && typeof b === 'number') return (a - b) * direction
  return String(a).localeCompare(String(b), undefined, { numeric: true }) * direction
}

function countText(shown: number, total: number): string {
  return shown === total ? `${total} total` : `${shown} of ${total}`
}

function emptyMessage<T>(rows: T[] | null, loadingText: string, emptyText: string): string {
  if (!rows) return loadingText
  return rows.length === 0 ? emptyText : 'Nothing matches the search.'
}
