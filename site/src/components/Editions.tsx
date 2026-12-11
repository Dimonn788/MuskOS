import { EDITIONS, type Edition } from '../content'
import { IconCheck } from './icons'

function EditionCard({ edition }: { edition: Edition }) {
  return (
    <article className={`edition ${edition.featured ? 'edition--featured' : ''}`}>
      {edition.featured && <span className="edition__tag">Рекомендуем</span>}
      <div className="edition__top">
        <h3 className="edition__name">{edition.name}</h3>
        <span className="edition__latin">{edition.latin}</span>
      </div>
      <p className="edition__tagline">{edition.tagline}</p>
      <p className="edition__text">{edition.text}</p>
      <ul className="edition__meta">
        {edition.meta.map((item) => (
          <li key={item}>{item}</li>
        ))}
      </ul>
    </article>
  )
}

export function Editions() {
  const standard = EDITIONS.find((edition) => edition.id === 'standard')
  const live = EDITIONS.find((edition) => edition.id === 'live')
  const rest = EDITIONS.filter((edition) => edition.id !== 'standard' && edition.id !== 'live')

  return (
    <section className="section section--editions" id="editions">
      <div className="container">
        <div className="section-head">
          <div>
            <p className="eyebrow">
              <span className="eyebrow__rule" aria-hidden="true" />
              Редакции
            </p>
            <h2 className="section-title">Одна система — пять характеров</h2>
          </div>
          <p className="section-lede">
            Общее ядро, общий установщик и общий канал обновлений. Отличается только
            то, с чем вы работаете каждый день.
          </p>
        </div>

        <div className="editions">
          {standard && <EditionCard edition={standard} />}
          {rest.map((edition) => (
            <EditionCard edition={edition} key={edition.id} />
          ))}

          {live && (
            <article className="edition edition--live">
              <div className="edition__live-main">
                <div className="edition__top">
                  <h3 className="edition__name">
                    {live.name}
                    <span className="edition__offline">
                      <IconCheck /> офлайн
                    </span>
                  </h3>
                  <span className="edition__latin">{live.latin}</span>
                </div>
                <p className="edition__tagline">{live.tagline}</p>
                <p className="edition__text">{live.text}</p>
              </div>
              <ul className="edition__meta edition__meta--row">
                {live.meta.map((item) => (
                  <li key={item}>{item}</li>
                ))}
              </ul>
            </article>
          )}
        </div>
      </div>
    </section>
  )
}
