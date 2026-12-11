import { SITE_CONFIG } from '../config'
import { USB_NOTE } from '../content'
import { IconArrowDown, IconShield } from './icons'

function truncateHash(hash: string): string {
  const head = hash.slice(0, 16)
  const tail = hash.slice(-8)
  return `${head}…${tail}`
}

export function Download() {
  return (
    <section className="section section--download" id="download">
      <div className="container">
        <div className="download">
          <div className="download__glow" aria-hidden="true" />

          <div className="download__main">
            <p className="eyebrow">
              <span className="eyebrow__rule" aria-hidden="true" />
              Загрузка
            </p>
            <h2 className="download__title">
              Заберите Renew
              <br />
              <span className="dim">с собой</span>
            </h2>
            <p className="download__lede">
              Один ISO со всем необходимым. Запишите на USB, загрузитесь и выберите
              «Установить» — или запустите Live-сессию, не трогая диск.
            </p>

            <dl className="download__specs">
              <div>
                <dt>Версия</dt>
                <dd>
                  {SITE_CONFIG.version} · {SITE_CONFIG.codename}
                </dd>
              </div>
              <div>
                <dt>Размер</dt>
                <dd>{SITE_CONFIG.isoSize}</dd>
              </div>
              <div className="download__specs-wide">
                <dt>SHA-256</dt>
                <dd>
                  <code title={SITE_CONFIG.isoSha256}>{truncateHash(SITE_CONFIG.isoSha256)}</code>
                  <span className="download__placeholder">заглушка</span>
                </dd>
              </div>
            </dl>

            <div className="download__actions">
              <a className="btn btn--gold btn--lg" href={SITE_CONFIG.isoUrl} rel="noopener">
                Скачать ISO
                <IconArrowDown className="btn__icon" />
              </a>
              <a className="btn btn--ghost" href={SITE_CONFIG.docsUrl} rel="noopener">
                Документация
              </a>
            </div>

            <p className="download__hint">
              Кнопка ведёт на страницу последнего релиза. Полная контрольная сумма
              публикуется рядом с образом и дублируется в манифесте обновлений.
            </p>
          </div>

          <aside className="download__side">
            <h3>Запись на USB</h3>
            <p>
              Подойдёт любой накопитель от 1 ГБ. В Linux — <code>dd</code>, в Windows —
              Rufus в режиме DD.
            </p>
            <div className="code-block">
              <code>{USB_NOTE}</code>
            </div>
            <p className="download__note">
              Rufus: выберите ISO и режим <strong>DD</strong>, а не ISO Image. Etcher и
              Ventoy тоже работают без настроек.
            </p>
            <div className="download__secure">
              <IconShield />
              <span>
                BIOS и UEFI, Secure Boot — по желанию. Установка не требует интернета.
              </span>
            </div>
          </aside>
        </div>
      </div>
    </section>
  )
}
