import { SITE_CONFIG } from './config'

export const NAV_LINKS = [
  { id: 'features', label: 'Возможности' },
  { id: 'editions', label: 'Редакции' },
  { id: 'updates', label: 'Обновления' },
  { id: 'download', label: 'Скачать' },
] as const

export const STATS = [
  { value: '≈ 250 МБ', label: 'размер ISO', hint: 'образ со всем необходимым' },
  { value: '2 ГБ', label: 'минимум RAM', hint: 'для рабочего стола' },
  { value: 'BIOS + UEFI', label: 'загрузка', hint: 'на любом железе' },
  { value: 'Офлайн', label: 'установка', hint: 'без сети и аккаунта' },
] as const

export type Feature = {
  id: string
  title: string
  text: string
  icon: 'desktop' | 'feather' | 'disc' | 'refresh' | 'globe' | 'gauge'
}

export const FEATURES: Feature[] = [
  {
    id: 'desktop',
    title: 'Премиальный рабочий стол',
    text: 'Тёмная тема, аккуратная типографика и выверенные отступы. Интерфейс выглядит дорого и при этом не нагружает систему.',
    icon: 'desktop',
  },
  {
    id: 'light',
    title: 'Лёгкость',
    text: 'Openbox и tint2 вместо тяжёлого окружения. Система загружается за секунды, а память остаётся у ваших задач.',
    icon: 'feather',
  },
  {
    id: 'offline',
    title: 'Установка без интернета',
    text: 'Все пакеты уже внутри ISO. Установщику не нужны сеть, аккаунт и загрузка зависимостей — достаточно USB.',
    icon: 'disc',
  },
  {
    id: 'updates',
    title: 'Обновления по воздуху',
    text: 'musk-update проверяет подписанный манифест, сверяет SHA-256 и ставит обновление целиком — без переустановки.',
    icon: 'refresh',
  },
  {
    id: 'russian',
    title: 'Русский интерфейс',
    text: 'Локализация из коробки: установщик, рабочий стол, утилиты и системные сообщения — на русском языке.',
    icon: 'globe',
  },
  {
    id: 'hardware',
    title: 'Слабое железо',
    text: 'Анимации рассчитаны на 30 fps и отключаются одним переключателем. Двух гигабайт памяти достаточно для работы.',
    icon: 'gauge',
  },
]

export type Edition = {
  id: string
  name: string
  latin: string
  tagline: string
  text: string
  meta: string[]
  featured?: boolean
}

export const EDITIONS: Edition[] = [
  {
    id: 'standard',
    name: 'Standard',
    latin: 'Standard',
    tagline: 'Основная редакция',
    text: 'Премиальный рабочий стол, файловый менеджер, офисные приложения и установка на диск.',
    meta: ['Рабочий стол', '~250 МБ'],
    featured: true,
  },
  {
    id: 'white',
    name: 'White',
    latin: 'White',
    tagline: 'Светлая тема',
    text: 'Тот же интерфейс в светлой палитре — для светлых помещений, печати и работы днём.',
    meta: ['Рабочий стол', '~250 МБ'],
  },
  {
    id: 'stream',
    name: 'Stream',
    latin: 'Stream',
    tagline: 'Мультимедиа',
    text: 'Кодеки, аппаратное ускорение видео и плеер с поддержкой современных форматов.',
    meta: ['Медиа', '~310 МБ'],
  },
  {
    id: 'console',
    name: 'Console',
    latin: 'Console',
    tagline: 'Только терминал',
    text: 'Минимальная сборка без графики: для серверов, автоматизации и очень старых машин.',
    meta: ['Терминал', '~120 МБ'],
  },
  {
    id: 'live',
    name: 'Live',
    latin: 'Live',
    tagline: 'Без установки',
    text: 'Загружается прямо с USB в оперативную память. Офлайн-сессия для восстановления, демонстрации и знакомства с системой — диск остаётся нетронутым.',
    meta: ['Офлайн', 'Работает из RAM', 'Без записи на диск'],
  },
]

export const UPDATE_NOTES_FALLBACK = [
  'Новый премиальный интерфейс: тёмная тема, типографика и аккуратные отступы.',
  'Плавные анимации с режимом для слабого железа: 30 fps и отключение одним переключателем.',
  'Поддержка сети и обновлений: проверка канала, сверка SHA-256 и установка целиком.',
  'Улучшен установщик: выбор диска, проверка разметки и понятный прогресс записи.',
  'Обновлён libvpx — стабильнее воспроизведение видео.',
  'Исправлены мелкие ошибки локализации и запуска на BIOS.',
]

export const UPDATE_STEPS = [
  { command: 'musk-update check', comment: 'проверить канал и версию' },
  { command: 'musk-update install', comment: 'скачать, сверить SHA-256 и установить' },
]

export const USB_NOTE = `sudo dd if=muskos-${SITE_CONFIG.version}${SITE_CONFIG.codename.toLowerCase()}.iso of=/dev/sdX bs=4M status=progress oflag=sync`
