/**
 * Единственный источник ссылок и публичных данных сайта.
 * Меняйте isoUrl здесь — кнопки скачивания обновятся везде.
 */
export const SITE_CONFIG = {
  product: 'MuskOS',
  version: '0.5.6',
  codename: 'Renew',
  isoUrl: 'https://github.com/Dimonn788/MuskOS/releases/download/v0.5.6-F23A/0.5.6.F23A.iso',
  repoUrl: 'https://github.com/Dimonn788/MuskOS',
  docsUrl: 'https://github.com/Dimonn788/MuskOS/tree/renew-0.5.5',
  releasesUrl: 'https://github.com/Dimonn788/MuskOS/releases',
  manifestUrl: '/updates/manifest.json',
  isoSize: '352 МБ',
  /** Заглушка до публикации контрольной суммы релиза. */
  isoSha256: 'CC4DCB73AC36BF5F637359BE981D5324766059DCAF972F6DB1160491964EAC56',
  year: 2026,
} as const
