import { useId } from 'react'

type LogoProps = {
  size?: number
  className?: string
  withFrame?: boolean
}

/** Геометрический знак: M с размахом крыльев пустельги. */
export function Logo({ size = 34, className = '', withFrame = true }: LogoProps) {
  const id = useId().replace(/[^a-zA-Z0-9_-]/g, '')
  const gradientId = `logo-gold-${id}`

  const svg = (
    <svg
      className="logo__svg"
      width={Math.round(size * 0.62)}
      height={Math.round(size * 0.62)}
      viewBox="0 0 40 36"
      fill="none"
      aria-hidden="true"
      focusable="false"
    >
      <defs>
        <linearGradient id={gradientId} x1="6" y1="6" x2="34" y2="31" gradientUnits="userSpaceOnUse">
          <stop offset="0" stopColor="#F2D49B" />
          <stop offset="0.55" stopColor="#D9AE63" />
          <stop offset="1" stopColor="#B98A44" />
        </linearGradient>
      </defs>
      <path
        d="M5 30V12.2L12.6 4.6 20 12l7.4-7.4L35 12.2V30"
        stroke={`url(#${gradientId})`}
        strokeWidth="2"
        strokeLinejoin="miter"
        strokeLinecap="square"
      />
      <path
        d="M20 19.4 23 23l-3 3.6L17 23l3-3.6Z"
        fill={`url(#${gradientId})`}
        opacity="0.9"
      />
    </svg>
  )

  return (
    <span
      className={`logo ${withFrame ? 'logo--framed' : ''} ${className}`.trim()}
      style={{ width: size, height: size }}
    >
      {svg}
    </span>
  )
}
