import { useEffect, useRef, useState } from 'react'
import { SITE_CONFIG } from '../config'
import { UPDATE_NOTES_FALLBACK, UPDATE_STEPS } from '../content'
import { isUpdateManifest, type UpdateManifest } from '../types'
import { IconArrowDown, IconCheck, IconCopy, IconRefresh, IconShield } from './icons'

type LoadState =
  | { status: 'loading' }
  | { status: 'ready'; data: UpdateManifest }
  | { status: 'error'; reason: string }

function formatDate(iso: string): string {
  const date = new Date(`${iso}T00:00:00`)
  if (Number.isNaN(date.getTime())) return iso
  return date.toLocaleDateString('ru-RU', { day: 'numeric', month: 'long', year: 'numeric' })
}

function formatSize(bytes: number): string {
  if (!Number.isFinite(bytes) || bytes <= 0) return 'размер уточняется'
  const mb = bytes / (1024 * 1024)
  if (mb < 1) return `${Math.max(1, Math.round(bytes / 1024))} КБ`
  if (mb < 1024) return `${mb.toFixed(1).replace('.', ',')} МБ`
  return `${(mb / 1024).toFixed(2).replace('.', ',')} ГБ`
}

/** «0.5.5renew» → база «0.5.5» + суффикс «renew» для аккуратной типографики. */
function splitVersion(version: string): { base: string; suffix: string } {
  const match = version.match(/^(\d+(?:\.\d+)*)(.*)$/)
  return match ? { base: match[1], suffix: match[2] } : { base: version, suffix: '' }
}

function VersionLine({ version, codename }: { version: string; codename: string }) {
  const { base, suffix } = splitVersion(version)
  return (
    <div className="update-version">
      <span className="update-version__num" title={version}>
        {base}
      </span>
      {suffix && <span className="update-version__suffix">{suffix}</span>}
      <span className="sr-only">{codename}</span>
    </div>
  )
}

function CopyButton({ value, label = 'Копировать' }: { value: string; label?: string }) {
  const [copied, setCopied] = useState(false)
  const timer = useRef<number | undefined>(undefined)

  useEffect(() => {
    return () => {
      if (timer.current !== undefined) window.clearTimeout(timer.current)
    }
  }, [])

  const handleCopy = async () => {
    try {
      await navigator.clipboard.writeText(value)
      setCopied(true)
      if (timer.current !== undefined) window.clearTimeout(timer.current)
      timer.current = window.setTimeout(() => setCopied(false), 2000)
    } catch {
      setCopied(false)
    }
  }

  return (
    <button
      type="button"
      className={`copy ${copied ? 'is-copied' : ''}`}
      onClick={handleCopy}
      aria-label={copied ? 'Скопировано' : label}
    >
      {copied ? <IconCheck /> : <IconCopy />}
      <span>{copied ? 'Скопировано' : label}</span>
      <span className="sr-only" role="status">
        {copied ? 'Значение скопировано в буфер обмена' : ''}
      </span>
    </button>
  )
}

function ManifestSkeleton() {
  return (
    <div className="update-skeleton" aria-hidden="true">
      <span className="skeleton skeleton--xl" />
      <span className="skeleton skeleton--sm" />
      <div className="skeleton-grid">
        <span className="skeleton" />
        <span className="skeleton" />
        <span className="skeleton" />
        <span className="skeleton" />
      </div>
      <span className="skeleton skeleton--line" />
      <span className="skeleton skeleton--line" />
      <span className="skeleton skeleton--line" />
      <span className="skeleton skeleton--line short" />
    </div>
  )
}

function ManifestBody({ manifest }: { manifest: UpdateManifest }) {
  return (
    <>
      <VersionLine version={manifest.version} codename={manifest.codename} />

      <dl className="update-meta">
        <div>
          <dt>Дата релиза</dt>
          <dd>{formatDate(manifest.released)}</dd>
        </div>
        <div>
          <dt>Размер</dt>
          <dd>{formatSize(manifest.size)}</dd>
        </div>
        <div>
          <dt>Канал</dt>
          <dd>{manifest.channel}</dd>
        </div>
        <div>
          <dt>Мин. версия</dt>
          <dd>{manifest.min_version}</dd>
        </div>
      </dl>

      <div className="update-notes">
        <h3>Что нового</h3>
        <ul>
          {manifest.notes.map((note) => (
            <li key={note}>{note}</li>
          ))}
        </ul>
      </div>

      <div className="sha-row">
        <div className="sha-row__text">
          <span className="sha-row__label">SHA-256</span>
          <code className="sha-row__value">{manifest.sha256}</code>
        </div>
        <CopyButton value={manifest.sha256} label="Копировать" />
      </div>

      <div className="update-actions">
        <a className="btn btn--gold" href={manifest.url} download rel="noopener">
          Скачать обновление
          <IconArrowDown className="btn__icon" />
        </a>
        <a className="btn btn--ghost btn--sm" href={SITE_CONFIG.releasesUrl} rel="noopener">
          Все релизы
        </a>
      </div>
      <p className="update-footnote">
        Обновление ставится целиком: musk-update скачивает архив, сверяет SHA-256 и
        применяет его без переустановки.
      </p>
    </>
  )
}

function ManifestFallback({ reason, onRetry }: { reason: string; onRetry: () => void }) {
  return (
    <div className="update-fallback">
      <VersionLine version={`${SITE_CONFIG.version}${SITE_CONFIG.codename.toLowerCase()}`} codename={SITE_CONFIG.codename} />
      <div className="notice" role="status">
        <span className="notice__title">Манифест недоступен</span>
        <span className="notice__text">
          {reason || 'Не удалось загрузить /updates/manifest.json.'} Показываем данные
          последнего известного релиза — установщик всё равно работает.
        </span>
      </div>

      <div className="update-notes">
        <h3>Что нового</h3>
        <ul>
          {UPDATE_NOTES_FALLBACK.map((note) => (
            <li key={note}>{note}</li>
          ))}
        </ul>
      </div>

      <div className="update-actions">
        <button type="button" className="btn btn--gold" onClick={onRetry}>
          Повторить
          <IconRefresh className="btn__icon" />
        </button>
        <a className="btn btn--ghost btn--sm" href={SITE_CONFIG.isoUrl} rel="noopener">
          Скачать ISO
        </a>
      </div>
      <p className="update-footnote">
        Манифест публикуется вместе с релизом. Если сайт открыт офлайн, проверьте
        обновления командой <code>musk-update check</code>.
      </p>
    </div>
  )
}

function UpdateTerminal() {
  const commands = UPDATE_STEPS.map((step) => step.command).join('\n')

  return (
    <div className="terminal">
      <div className="terminal__bar">
        <span className="terminal__dots" aria-hidden="true">
          <span />
          <span />
          <span />
        </span>
        <span className="terminal__title">musk-update · терминал</span>
        <CopyButton value={commands} label="Копировать" />
      </div>
      <div className="terminal__body">
        {UPDATE_STEPS.map((step) => (
          <div className="terminal__group" key={step.command}>
            <div className="terminal__line">
              <span className="terminal__prompt" aria-hidden="true">
                $
              </span>
              <code>{step.command}</code>
              <span className="terminal__comment">{step.comment}</span>
            </div>
            <div className="terminal__output">
              {step.command.endsWith('check')
                ? `→ канал stable, доступна версия ${SITE_CONFIG.version}renew`
                : '→ SHA-256 подтверждён · установка завершена'}
            </div>
          </div>
        ))}
        <div className="terminal__line terminal__line--last">
          <span className="terminal__prompt" aria-hidden="true">
            $
          </span>
          <span className="terminal__caret" aria-hidden="true" />
        </div>
      </div>
    </div>
  )
}

export function Updates() {
  const [state, setState] = useState<LoadState>({ status: 'loading' })
  const [attempt, setAttempt] = useState(0)

  useEffect(() => {
    const controller = new AbortController()
    let cancelled = false
    setState({ status: 'loading' })

    fetch(SITE_CONFIG.manifestUrl, {
      cache: 'no-store',
      signal: controller.signal,
      headers: { Accept: 'application/json' },
    })
      .then(async (response) => {
        if (!response.ok) throw new Error(`HTTP ${response.status}`)
        const data: unknown = await response.json()
        if (!isUpdateManifest(data)) throw new Error('Некорректный формат манифеста')
        if (!cancelled) setState({ status: 'ready', data })
      })
      .catch((error: unknown) => {
        if (cancelled || controller.signal.aborted) return
        setState({
          status: 'error',
          reason: error instanceof Error ? error.message : 'Неизвестная ошибка',
        })
      })

    return () => {
      cancelled = true
      controller.abort()
    }
  }, [attempt])

  return (
    <section className="section section--updates" id="updates">
      <div className="container">
        <div className="section-head">
          <div>
            <p className="eyebrow">
              <span className="eyebrow__rule" aria-hidden="true" />
              Обновления
            </p>
            <h2 className="section-title">
              Обновляется тихо, <span className="dim">как и должно</span>
            </h2>
          </div>
          <p className="section-lede">
            Один манифест, один архив, проверка SHA-256. Никаких переустановок,
            сломанных зависимостей и «а теперь перезагрузите три раза».
          </p>
        </div>

        <div className="updates__grid">
          <div className="update-panel">
            <div className="update-panel__head">
              <div className="update-panel__status">
                <span
                  className={`status-dot ${state.status === 'error' ? 'is-warn' : ''}`}
                  aria-hidden="true"
                />
                <span>
                  {state.status === 'ready'
                    ? 'Последний релиз'
                    : state.status === 'error'
                      ? 'Офлайн-режим'
                      : 'Проверяем манифест'}
                </span>
              </div>
              <span className="pill">
                {state.status === 'ready' ? state.data.channel : 'stable'}
              </span>
            </div>

            {state.status === 'loading' && <ManifestSkeleton />}
            {state.status === 'ready' && <ManifestBody manifest={state.data} />}
            {state.status === 'error' && (
              <ManifestFallback
                reason={state.reason}
                onRetry={() => setAttempt((value) => value + 1)}
              />
            )}
          </div>

          <aside className="update-aside">
            <h3 className="aside-title">Как обновиться</h3>
            <p className="aside-text">
              Проверка запускается при загрузке системы и раз в сутки. Вручную —
              двумя командами в терминале.
            </p>

            <UpdateTerminal />

            <div className="update-note">
              <IconShield className="update-note__icon" />
              <div>
                <strong>HTTPS и SHA-256</strong>
                <p>
                  Архив скачивается только по HTTPS. Перед установкой musk-update
                  сверяет контрольную сумму с манифестом и отказывается от
                  повреждённого файла.
                </p>
              </div>
            </div>

            <p className="aside-source">
              Источник данных: <code>/updates/manifest.json</code>
            </p>
          </aside>
        </div>
      </div>
    </section>
  )
}
