import { SITE_CONFIG } from '../config'
import { Logo } from './Logo'

export function Footer() {
  return (
    <footer className="footer">
      <div className="container">
        <div className="footer__top">
          <div className="footer__brand">
            <div className="footer__brand-row">
              <Logo size={30} />
              <span className="footer__name">MuskOS</span>
            </div>
            <p className="footer__tagline">
              {SITE_CONFIG.version} «{SITE_CONFIG.codename}» · канал stable
            </p>
          </div>

          <nav className="footer__links" aria-label="Ссылки в подвале">
            <a href={SITE_CONFIG.docsUrl} rel="noopener">
              Документация
            </a>
            <a href="#updates">Обновления</a>
            <a href={SITE_CONFIG.releasesUrl} rel="noopener">
              Релизы
            </a>
            <a href={SITE_CONFIG.repoUrl} rel="noopener">
              GitHub
            </a>
          </nav>

          <div className="footer__meta">
            <span>© {SITE_CONFIG.year} MuskOS</span>
            <span className="footer__alpine">Сделано на Alpine Linux</span>
          </div>
        </div>

        <div className="footer__bottom">
          <span>MuskOS — независимый проект. Alpine Linux — торговая марка соответствующего владельца.</span>
          <span className="footer__version">{SITE_CONFIG.version}</span>
        </div>
      </div>
    </footer>
  )
}
