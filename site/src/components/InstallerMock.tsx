import { useState } from 'react'
import { IconCheck } from './icons'

type Disk = {
  id: string
  device: string
  size: string
  kind: string
  note?: string
}

const DISKS: Disk[] = [
  { id: 'sda', device: '/dev/sda', size: '256 ГБ', kind: 'SSD', note: 'системный' },
  { id: 'sdb', device: '/dev/sdb', size: '1 ТБ', kind: 'HDD', note: 'данные' },
]

const STEPS = [
  { label: 'Язык', state: 'done' },
  { label: 'Диск', state: 'done' },
  { label: 'Установка', state: 'active' },
] as const

export function InstallerMock() {
  const [selected, setSelected] = useState<string>('sda')

  return (
    <div className="mock-wrap">
      <div className="mock" aria-label="Макет установщика MuskOS 0.5.5">
        <div className="mock__titlebar">
          <div className="mock__dots" aria-hidden="true">
            <span />
            <span />
            <span />
          </div>
          <div className="mock__title">
            Установка MuskOS <span>· Renew</span>
          </div>
          <div className="mock__badge">0.5.5</div>
        </div>

        <div className="mock__body">
          <aside className="mock__sidebar" aria-label="Шаги установки">
            <div className="mock__sidebar-title">Шаги</div>
            <ol className="mock__steps">
              {STEPS.map((step, index) => (
                <li key={step.label} className={`mock-step mock-step--${step.state}`}>
                  <span className="mock-step__marker" aria-hidden="true">
                    {step.state === 'done' ? <IconCheck /> : index + 1}
                  </span>
                  <span className="mock-step__label">{step.label}</span>
                </li>
              ))}
            </ol>
            <div className="mock__sidebar-foot">
              <span className="mock__pulse" aria-hidden="true" />
              Без сети
            </div>
          </aside>

          <div className="mock__main">
            <div className="mock__head">
              <div>
                <p className="mock__head-title">Куда установить</p>
                <p className="mock__head-note">Данные на выбранном диске будут заменены.</p>
              </div>
              <span className="mock__tag">UEFI</span>
            </div>

            <div className="mock__disks" role="group" aria-label="Выбор диска">
              {DISKS.map((disk) => {
                const isSelected = selected === disk.id
                return (
                  <button
                    key={disk.id}
                    type="button"
                    className={`disk ${isSelected ? 'is-selected' : ''}`}
                    aria-pressed={isSelected}
                    onClick={() => setSelected(disk.id)}
                  >
                    <span className="disk__main">
                      <span className="disk__device">{disk.device}</span>
                      <span className="disk__meta">
                        {disk.size} · {disk.kind}
                        {disk.note ? ` · ${disk.note}` : ''}
                      </span>
                    </span>
                    <span className="disk__radio" aria-hidden="true">
                      <span />
                    </span>
                  </button>
                )
              })}
            </div>

            <div className="mock__progress">
              <div className="mock__progress-head">
                <span>Запись образа</span>
                <span className="mock__progress-value">64%</span>
              </div>
              <div
                className="mock__bar"
                role="progressbar"
                aria-valuenow={64}
                aria-valuemin={0}
                aria-valuemax={100}
                aria-label="Прогресс установки"
              >
                <div className="mock__bar-fill" style={{ width: '64%' }}>
                  <span className="mock__bar-shine" aria-hidden="true" />
                </div>
              </div>
              <div className="mock__log">
                <span className="mock__log-arrow" aria-hidden="true">
                  →
                </span>
                распаковка образа · осталось около 40 секунд
              </div>
            </div>
          </div>
        </div>
      </div>
    </div>
  )
}
