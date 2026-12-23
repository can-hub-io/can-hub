import { useState, type ReactNode } from 'react'
import { Button, type ButtonProps } from './button'
import { Dialog, DialogContent, DialogFooter, DialogHeader, DialogTitle } from './dialog'

export interface Confirmation {
  title: string
  description?: ReactNode
  confirmLabel: string
  destructive?: boolean
}

export function ConfirmButton({ title, description, confirmLabel, destructive, onConfirm, children, ...props }:
  Omit<ButtonProps, 'onClick'> & Confirmation & { onConfirm: () => void; children: ReactNode }) {
  const [open, setOpen] = useState(false)

  return (
    <>
      <Button {...props} onClick={() => setOpen(true)}>{children}</Button>
      {open && (
        <ConfirmDialog
          title={title}
          description={description}
          confirmLabel={confirmLabel}
          destructive={destructive}
          onConfirm={onConfirm}
          onClose={() => setOpen(false)}
        />
      )}
    </>
  )
}

export function ConfirmDialog({ title, description, confirmLabel, destructive, onConfirm, onClose }: Confirmation & {
  onConfirm: () => void
  onClose: () => void
}) {
  const confirm = () => {
    onClose()
    onConfirm()
  }

  return (
    <Dialog open onOpenChange={(open) => !open && onClose()}>
      <DialogContent>
        <DialogHeader><DialogTitle>{title}</DialogTitle></DialogHeader>
        {description && <p className="text-sm text-gray-600">{description}</p>}
        <DialogFooter>
          <Button variant="outline" onClick={onClose}>Cancel</Button>
          <Button variant={destructive ? 'destructive' : 'default'} onClick={confirm}>{confirmLabel}</Button>
        </DialogFooter>
      </DialogContent>
    </Dialog>
  )
}
