import { useEffect, useState } from 'react'
import { NAV_LINKS } from '../content'
import { SITE_CONFIG } from '../config'
import { Logo } from './Logo'
import { IconArrowDown, IconClose, IconMenu } from './icons'

export function Nav() {
  const [scrolled, setScrolled] = useState(false)
  const [open, setOpen] = useState(false)
  const [active, setActive] = useState<string>('')

  useEffect(() => {
    const onScroll = () => setScrolled(window.scrollY > 12)
    onScroll()
    window.addEventListener('scroll', onScroll, { passive: true })
    return () => window.removeEventListener('scroll', onScroll)
  }, [])

  useEffect(() => {
    const sections = NAV_LINKS.map((link) => document.getElementById(link.id)).filter(
      (el): el is HTMLElement => el !== null,
    )
    if (sections.length === 0) return

    const observer = new IntersectionObserver(
      (entries) => {
        for (const entry of entries) {
          if (entry.isIntersecting) setActive(entry.target.id)
        }
      },
      { rootMargin: '-45% 0px -50% 0px', threshold: 0 },
    )
    sections.forEach((section) => observer.observe(section))
    return () => observer.disconnect()
  }, [])

  useEffect(() => {
    if (!open) return
    const onKey = (event: KeyboardEvent) => {
      if (event.key === 'Escape') setOpen(false)
    }
    window.addEventListener('keydown', onKey)
    return () => window.removeEventListener('keydown', onKey)
  }, [open])

  return (
    <header className={`nav ${scrolled ? 'nav--scrolled' : ''} ${open ? 'nav--open' : ''}`}>
      <div className="container nav__inner">
        <a className="brand" href="#top">
          <Logo />
          <span className="brand__text">
            <span className="brand__name">MuskOS</span>
            <span className="brand__version">{SITE_CONFIG.version}</span>
          </span>
        </a>

        <nav className="nav__links" aria-label="Основная навигация">
          {NAV_LINKS.map((link) => (
            <a
              key={link.id}
              className={`nav__link ${active === link.id ? 'is-active' : ''}`}
              href={`#${link.id}`}
              aria-current={active === link.id ? 'true' : undefined}
            >
              {link.label}
            </a>
          ))}
        </nav>

        <div className="nav__actions">
          <a className="btn btn--gold btn--sm nav__cta" href={SITE_CONFIG.isoUrl} rel="noopener">
            Скачать ISO
            <IconArrowDown className="btn__icon" />
          </a>
          <button
            type="button"
            className="nav__burger"
            aria-label={open ? 'Закрыть меню' : 'Открыть меню'}
            aria-expanded={open}
            aria-controls="mobile-menu"
            onClick={() => setOpen((value) => !value)}
          >
            {open ? <IconClose /> : <IconMenu />}
          </button>
        </div>
      </div>

      <div id="mobile-menu" className="nav__drawer" hidden={!open}>
        <nav className="nav__drawer-links" aria-label="Мобильная навигация">
          {NAV_LINKS.map((link) => (
            <a
              key={link.id}
              className="nav__drawer-link"
              href={`#${link.id}`}
              onClick={() => setOpen(false)}
            >
              <span>{link.label}</span>
              <span className="nav__drawer-index">0{NAV_LINKS.indexOf(link) + 1}</span>
            </a>
          ))}
        </nav>
        <a className="btn btn--gold nav__drawer-cta" href={SITE_CONFIG.isoUrl} rel="noopener">
          Скачать ISO
          <IconArrowDown className="btn__icon" />
        </a>
      </div>
    </header>
  )
}
