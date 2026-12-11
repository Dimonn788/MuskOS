/**
 * Единственный источник ссылок и публичных данных сайта.
 * Меняйте isoUrl здесь — кнопки скачивания обновятся везде.
 */
export const SITE_CONFIG = {
  product: 'MuskOS',
  version: '0.5.6',
  codename: 'Renew',
  isoUrl: 'https://github.com/Dimonn788/MuskOS/releases/download/v0.5.6-3A97/0.5.6.3A97.iso',
  repoUrl: 'https://github.com/Dimonn788/MuskOS',
  docsUrl: 'https://github.com/Dimonn788/MuskOS/tree/renew-0.5.5',
  releasesUrl: 'https://github.com/Dimonn788/MuskOS/releases',
  manifestUrl: '/updates/manifest.json',
  isoSize: '352 МБ',
  /** Заглушка до публикации контрольной суммы релиза. */
  isoSha256: 'C22D9DECAC3D60D0981C7D5A3CA1E470874657A1E10C9116CCD42292691C6599',
  year: 2026,
} as const
