import { SITE_CONFIG } from '../config'
import { InstallerMock } from './InstallerMock'
import { IconArrowDown, IconArrowRight } from './icons'

export function Hero() {
  return (
    <section className="hero" id="top">
      <div className="hero__backdrop" aria-hidden="true">
        <div className="aurora">
          <span className="aurora__blob aurora__blob--a" />
          <span className="aurora__blob aurora__blob--b" />
          <span className="aurora__blob aurora__blob--c" />
        </div>
        <div className="hero__grid" />
      </div>

      <div className="container hero__inner">
        <div className="hero__copy">
          <p className="eyebrow">
            <span className="eyebrow__rule" aria-hidden="true" />
            MUSKOS {SITE_CONFIG.version} · {SITE_CONFIG.codename.toUpperCase()}
          </p>

          <h1 className="hero__title">
            Система, которая <em>уважает</em> ваше железо
          </h1>

          <p className="hero__lede">
            Лёгкая операционная система на Alpine Linux с премиальным рабочим столом.
            Ставится без интернета, обновляется по воздуху и остаётся быстрой даже
            на машинах, которым давно пора на покой.
          </p>

          <div className="hero__ctas">
            <a className="btn btn--gold" href={SITE_CONFIG.isoUrl} rel="noopener">
              Скачать ISO
              <IconArrowDown className="btn__icon" />
            </a>
            <a className="btn btn--ghost" href="#updates">
              Проверить обновления
              <IconArrowRight className="btn__icon" />
            </a>
          </div>

          <ul className="hero__meta">
            <li>{SITE_CONFIG.isoSize}</li>
            <li>BIOS + UEFI</li>
            <li>SHA-256</li>
            <li>Русский интерфейс</li>
          </ul>
        </div>

        <div className="hero__visual">
          <InstallerMock />
        </div>
      </div>

      <div className="container">
        <div className="hero__scroll" aria-hidden="true">
          <span className="hero__scroll-line" />
          <span>0.5.5 · Renew</span>
        </div>
      </div>
    </section>
  )
}
