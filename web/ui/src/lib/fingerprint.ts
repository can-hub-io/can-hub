const FINGERPRINT_HEX_LENGTH = 64

export function fingerprintError(text: string): string | null {
  if (new RegExp(`^[0-9a-f]{${FINGERPRINT_HEX_LENGTH}}$`).test(text)) return null
  return `A fingerprint is ${FINGERPRINT_HEX_LENGTH} hex characters; this one has ${text.length}`
}

export const normalizeFingerprint = (text: string) => text.trim().toLowerCase()
