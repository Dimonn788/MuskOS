/**
 * Единственный источник ссылок и публичных данных сайта.
 * Меняйте isoUrl здесь — кнопки скачивания обновятся везде.
 */
export const SITE_CONFIG = {
  product: 'MuskOS',
  version: '0.5.5',
  codename: 'Renew',
  isoUrl: 'https://github.com/Dimonn788/MuskOS/releases/download/v0.5.5-D077/0.5.5.D077.iso',
  repoUrl: 'https://github.com/Dimonn788/MuskOS',
  docsUrl: 'https://github.com/Dimonn788/MuskOS/tree/renew-0.5.5',
  releasesUrl: 'https://github.com/Dimonn788/MuskOS/releases',
  manifestUrl: '/updates/manifest.json',
  isoSize: '243 МБ',
  /** Заглушка до публикации контрольной суммы релиза. */
  isoSha256: '912A4674867B2424D22FDC5268466598F0766F1635A85C5CA447D22DBCF66D36',
  year: 2026,
} as const
