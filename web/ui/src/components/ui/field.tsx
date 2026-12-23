import { useId, type ReactNode } from 'react'
import { cn } from '../../lib/utils'
import { selectClass } from '../../lib'
import { chosen, type Choice, type ChoiceValue } from '../../lib/choice'
import { Input } from './input'

export function Field({ label, hint, error, children }: {
  label: string
  hint?: ReactNode
  error?: string | null
  children: (id: string) => ReactNode
}) {
  const id = useId()
  return (
    <div className="space-y-1.5">
      <label className="block text-sm font-medium text-gray-800" htmlFor={id}>{label}</label>
      {children(id)}
      {hint && <p className="text-xs text-gray-600">{hint}</p>}
      {error && <p className="text-xs text-red-600">{error}</p>}
    </div>
  )
}

const OTHER = '\u0000other'

export function ChoiceField({ label, hint, choices, value, onChange, otherLabel, otherPlaceholder }: {
  label: string
  hint?: ReactNode
  choices: Choice[]
  value: ChoiceValue
  onChange: (value: ChoiceValue) => void
  otherLabel: string
  otherPlaceholder: string
}) {
  const listed = choices.some((choice) => choice.value === value.text)
  const typing = value.typed || (value.text !== '' && !listed)
  return (
    <Field label={label} hint={hint}>
      {(id) => (
        <>
          <select
            id={id}
            className={cn(selectClass, 'w-full')}
            value={typing ? OTHER : value.text}
            onChange={(e) => onChange(e.target.value === OTHER ? { text: '', typed: true } : chosen(e.target.value))}
          >
            <option value="" disabled>Choose…</option>
            {choices.map((choice) => <option key={choice.value} value={choice.value}>{choice.label}</option>)}
            <option value={OTHER}>{otherLabel}</option>
          </select>
          {typing && (
            <Input
              aria-label={`${label}: ${otherPlaceholder}`}
              placeholder={otherPlaceholder}
              value={value.text}
              autoFocus={value.typed}
              onChange={(e) => onChange({ text: e.target.value, typed: true })}
            />
          )}
        </>
      )}
    </Field>
  )
}
