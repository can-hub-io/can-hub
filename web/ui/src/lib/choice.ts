export interface Choice {
  value: string
  label: string
}

// Picked from the choices, or typed by hand for something not connected yet.
export interface ChoiceValue {
  text: string
  typed: boolean
}

export const chosen = (text: string): ChoiceValue => ({ text, typed: false })

export const sameLabel = (name: string): Choice => ({ value: name, label: name })
