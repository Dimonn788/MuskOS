import { STATS } from '../content'

export function Stats() {
  return (
    <section className="stats" aria-label="Ключевые характеристики">
      <div className="container">
        <dl className="stats__strip">
          {STATS.map((stat) => (
            <div className="stat" key={stat.label}>
              <dt className="stat__label">{stat.label}</dt>
              <dd className="stat__value">{stat.value}</dd>
              <dd className="stat__hint">{stat.hint}</dd>
            </div>
          ))}
        </dl>
      </div>
    </section>
  )
}
