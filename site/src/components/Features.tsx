import type { CSSProperties } from 'react'
import { FEATURES, type Feature } from '../content'
import {
  IconDesktop,
  IconDisc,
  IconFeather,
  IconGauge,
  IconGlobe,
  IconRefresh,
  type IconComponent,
} from './icons'

const ICONS: Record<Feature['icon'], IconComponent> = {
  desktop: IconDesktop,
  feather: IconFeather,
  disc: IconDisc,
  refresh: IconRefresh,
  globe: IconGlobe,
  gauge: IconGauge,
}

export function Features() {
  return (
    <section className="section section--features" id="features">
      <div className="container">
        <div className="section-head">
          <div>
            <p className="eyebrow">
              <span className="eyebrow__rule" aria-hidden="true" />
              Возможности
            </p>
            <h2 className="section-title">
              Всё, что нужно. <br />
              <span className="dim">Ничего лишнего.</span>
            </h2>
          </div>
          <p className="section-lede">
            MuskOS собран вокруг одной идеи: система должна быть незаметной. Быстрый
            рабочий стол, предсказуемые обновления и ни одного гигабайта впустую.
          </p>
        </div>

        <ul className="features">
          {FEATURES.map((feature, index) => {
            const Icon = ICONS[feature.icon]
            return (
              <li className="feature" key={feature.id} style={{ '--i': index } as CSSProperties}>
                <span className="feature__icon" aria-hidden="true">
                  <Icon />
                </span>
                <h3 className="feature__title">{feature.title}</h3>
                <p className="feature__text">{feature.text}</p>
                <span className="feature__index" aria-hidden="true">
                  {String(index + 1).padStart(2, '0')}
                </span>
              </li>
            )
          })}
        </ul>
      </div>
    </section>
  )
}
