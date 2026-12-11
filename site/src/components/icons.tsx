import type { ComponentType, SVGProps } from 'react'

type IconProps = SVGProps<SVGSVGElement>

const base: IconProps = {
  viewBox: '0 0 24 24',
  fill: 'none',
  stroke: 'currentColor',
  strokeWidth: 1.5,
  strokeLinecap: 'round',
  strokeLinejoin: 'round',
  'aria-hidden': true,
  focusable: 'false',
}

export type IconComponent = ComponentType<IconProps>

export const IconDesktop: IconComponent = (props) => (
  <svg {...base} {...props}>
    <rect x="2.5" y="4" width="19" height="12.5" rx="2" />
    <path d="M9 20.5h6M12 16.5v4" />
    <path d="M2.5 12.5h19" opacity="0.55" />
  </svg>
)

export const IconFeather: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="M20.2 3.8a6.15 6.15 0 0 0-8.7 0L4 11.3V20h8.7l7.5-7.5a6.15 6.15 0 0 0 0-8.7Z" />
    <path d="M16 8 7 17M14.5 5.5 5.5 14.5M18 12h-5M12 18v-5" />
  </svg>
)

export const IconDisc: IconComponent = (props) => (
  <svg {...base} {...props}>
    <circle cx="12" cy="12" r="9" />
    <circle cx="12" cy="12" r="3.2" />
    <path d="M12 3v2.2M12 18.8V21M3 12h2.2M18.8 12H21" opacity="0.55" />
  </svg>
)

export const IconRefresh: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="M20 12a8 8 0 0 1-13.7 5.6L4 15.4" />
    <path d="M4 12a8 8 0 0 1 13.7-5.6L20 8.6" />
    <path d="M4 20v-4.6h4.6M20 4v4.6h-4.6" />
  </svg>
)

export const IconGlobe: IconComponent = (props) => (
  <svg {...base} {...props}>
    <circle cx="12" cy="12" r="9" />
    <path d="M3 12h18" />
    <path d="M12 3c2.5 2.4 3.9 5.5 3.9 9s-1.4 6.6-3.9 9c-2.5-2.4-3.9-5.5-3.9-9S9.5 5.4 12 3Z" />
  </svg>
)

export const IconGauge: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="M4 18a8 8 0 1 1 16 0" />
    <path d="m12 14 3.6-4.4" />
    <circle cx="12" cy="14.6" r="1.4" />
    <path d="M4 18h2M18 18h2M12 6V4" opacity="0.55" />
  </svg>
)

export const IconShield: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="M12 2.8 5 5.6v5.2c0 4.4 2.9 8.3 7 10.4 4.1-2.1 7-6 7-10.4V5.6L12 2.8Z" />
    <path d="m8.9 11.7 2.1 2.1 4.1-4.4" />
  </svg>
)

export const IconArrowRight: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="M4.5 12h15M13.5 6l6 6-6 6" />
  </svg>
)

export const IconArrowDown: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="M12 4.5v15M6 13.5l6 6 6-6" />
  </svg>
)

export const IconCopy: IconComponent = (props) => (
  <svg {...base} {...props}>
    <rect x="8.5" y="8.5" width="12" height="12" rx="2" />
    <path d="M15.5 8.5v-2a2 2 0 0 0-2-2h-8a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h2" />
  </svg>
)

export const IconCheck: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="m4.5 12.5 5 5 10-11" />
  </svg>
)

export const IconMenu: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="M4 7h16M4 12h16M4 17h16" />
  </svg>
)

export const IconClose: IconComponent = (props) => (
  <svg {...base} {...props}>
    <path d="M6 6l12 12M18 6 6 18" />
  </svg>
)
