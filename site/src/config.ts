/**
 * Единственный источник ссылок и публичных данных сайта.
 * Меняйте isoUrl здесь — кнопки скачивания обновятся везде.
 */
export const SITE_CONFIG = {
  product: 'MuskOS',
  version: '0.5.6',
  codename: 'Renew',
  isoUrl: 'https://github.com/Dimonn788/MuskOS/releases/download/v0.5.6-E059/0.5.6.E059.iso',
  repoUrl: 'https://github.com/Dimonn788/MuskOS',
  docsUrl: 'https://github.com/Dimonn788/MuskOS/tree/renew-0.5.5',
  releasesUrl: 'https://github.com/Dimonn788/MuskOS/releases',
  manifestUrl: '/updates/manifest.json',
  isoSize: '352 МБ',
  /** Заглушка до публикации контрольной суммы релиза. */
  isoSha256: 'CB6E0B3BF220D31A40CEE699C0B3DB33D043B098D60510B5DA66276AECF53183',
  year: 2026,
} as const
