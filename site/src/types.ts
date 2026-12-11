export type UpdateManifest = {
  version: string
  codename: string
  channel: string
  released: string
  min_version: string
  size: number
  sha256: string
  url: string
  notes: string[]
}

export function isUpdateManifest(value: unknown): value is UpdateManifest {
  if (typeof value !== 'object' || value === null) return false
  const m = value as Record<string, unknown>
  return (
    typeof m.version === 'string' &&
    typeof m.codename === 'string' &&
    typeof m.channel === 'string' &&
    typeof m.released === 'string' &&
    typeof m.min_version === 'string' &&
    typeof m.size === 'number' &&
    typeof m.sha256 === 'string' &&
    typeof m.url === 'string' &&
    Array.isArray(m.notes) &&
    m.notes.every((n) => typeof n === 'string')
  )
}
