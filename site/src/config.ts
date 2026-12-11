/**
 * Единственный источник ссылок и публичных данных сайта.
 * Меняйте isoUrl здесь — кнопки скачивания обновятся везде.
 */
export const SITE_CONFIG = {
  product: 'MuskOS',
  version: '0.5.5',
  codename: 'Renew',
  isoUrl: 'https://github.com/Dimonn788/MuskOS/releases/download/v0.5.5-3B73/0.5.5.3B73.iso',
  repoUrl: 'https://github.com/Dimonn788/MuskOS',
  docsUrl: 'https://github.com/Dimonn788/MuskOS/tree/renew-0.5.5',
  releasesUrl: 'https://github.com/Dimonn788/MuskOS/releases',
  manifestUrl: '/updates/manifest.json',
  isoSize: '347 МБ',
  /** Заглушка до публикации контрольной суммы релиза. */
  isoSha256: 'CD58F91BBF5236B8B33D06C4D59A6AFB327B9481F25A81DA848F10694DCBB3DF',
  year: 2026,
} as const
