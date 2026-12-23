export interface Point {
  at: number
  value: number
}

// Samples further apart than this have something missing between them: a tab in
// the background or a hub that stopped answering. The line breaks there.
const GAP_MS = 5_000

const WIDTH = 240
const HEADROOM = 1.15
const STROKE_MARGIN = 2

export function Sparkline({ points, now, windowMs, height, className, filled }: {
  points: Point[]
  now: number
  windowMs: number
  height: number
  className: string
  filled?: boolean
}) {
  const start = now - windowMs
  const top = Math.max(1, ...points.map((point) => point.value)) * HEADROOM
  const x = (at: number) => ((at - start) / windowMs) * WIDTH
  const y = (value: number) => height - STROKE_MARGIN - (value / top) * (height - 2 * STROKE_MARGIN)
  const segments = segmentsOf(points.filter((point) => point.at >= start))

  return (
    <svg
      viewBox={`0 0 ${WIDTH} ${height}`}
      preserveAspectRatio="none"
      width="100%"
      height={height}
      aria-hidden="true"
      className={className}
    >
      {segments.map((segment) => {
        const line = segment.map((point) => `${x(point.at).toFixed(1)},${y(point.value).toFixed(1)}`).join(' ')
        const area = `${x(segment[0].at).toFixed(1)},${height} ${line} ${x(segment[segment.length - 1].at).toFixed(1)},${height}`
        return (
          <g key={segment[0].at}>
            {filled && <polygon points={area} fill="currentColor" fillOpacity={0.12} />}
            <polyline
              points={line}
              fill="none"
              stroke="currentColor"
              strokeWidth={1.75}
              strokeLinejoin="round"
              vectorEffect="non-scaling-stroke"
            />
          </g>
        )
      })}
    </svg>
  )
}

function segmentsOf(points: Point[]): Point[][] {
  const segments: Point[][] = []
  let previousAt = -Infinity
  for (const point of points) {
    if (point.at - previousAt > GAP_MS) segments.push([])
    segments[segments.length - 1].push(point)
    previousAt = point.at
  }
  return segments
}
